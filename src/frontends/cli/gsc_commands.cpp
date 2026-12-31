#include "gsc_commands.hpp"
#ifndef MICA_ARCHIVE
#include "gsc_batch.hpp"
#include "../../engine/gpu/common/formats/gsc_source.hpp"
#include "../../engine/gpu/common/formats/bmp_layout.hpp"
#endif
#include "../../engine/gpu/common/formats/gsc1.hpp"
#include "../../engine/common/file_io.hpp"
#include <fstream>
#include <iostream>

namespace mica::gsc {
namespace {
namespace fs = std::filesystem;

bool signature(const std::string& path, const char* magic) {
    std::ifstream input(shfile::inputPath(fs::u8path(path)), std::ios::binary);
    char tag[4];
    return input.read(tag, 4) && std::memcmp(tag, magic, 4) == 0;
}

#ifdef MICA_CUDA
int selfTest() {
    // Exercise the loaded binary in memory, including alpha and PNG
    // readback. No files or external codecs are required.
    Codec codec;
    const auto& ctx = codec.context();
    const auto& card = ctx.cards.at(ctx.selected);
    std::cout << card.ordinal << "  " << card.name << "  sm_" << card.sm()
              << "  CUDA " << ctx.version / 1000 << '.' << (ctx.version % 1000) / 10 << "  "
              << (ctx.native ? "cubin sm_" : "PTX compute_") << (ctx.native ? ctx.native : ctx.ptx)
              << "\n显存 " << (ctx.totalBytes >> 20) << " MiB · 设备缓冲预算 " << (ctx.limit >> 20) << " MiB\n";
    constexpr U w=257, h=129;
    Bytes samples(w*h*4);
    for (U i=0;i<w*h;++i) {
        samples[i*4]=Byte(i);
        samples[i*4+1]=Byte(i/w);
        samples[i*4+2]=Byte((i%w)*7+i/w);
        samples[i*4+3]=Byte(i%19 ? 255 : 0);
    }
    auto bytes = codec.encodeBytes(samples.data(), samples.size());
    check(codec.decode(bytes.data(), bytes.size()) == samples, "CUDA byte round trip failed");
    auto image = codec.encodeImage(samples.data(), w, h, 4).copy();
    auto png = codec.decodePng(image);
    auto roundtrip = codec.encodePng(png);
    check(codec.decode(roundtrip.data(), roundtrip.size()) == samples, "CUDA PNG round trip failed");
    std::cout << "PASS · GSC1 / RGBA / PNG · 设备缓冲峰值 " << ctx.peak << " B\n";
    return 0;
}

#endif

#ifndef MICA_ARCHIVE
Bytes read(const std::string& path, std::optional<uintmax_t> expected = {}) {
    std::ifstream input(shfile::inputPath(fs::u8path(path)), std::ios::binary | std::ios::ate);
    auto n = input.tellg();
    check(n > 0 && n <= std::streamoff(source::maxStream), "Cannot open GSC1 input or length exceeds 512 MiB");
    if (expected) check(static_cast<uintmax_t>(n) == *expected, "Batch source changed since enumeration");
    Bytes data(static_cast<size_t>(n));
    input.seekg(0);
    check(bool(input.read(reinterpret_cast<char*>(data.data()), data.size())) && input.peek() == EOF,
          "GSC1 input changed during reading");
    return data;
}

void describe(const Frame& f, size_t size) {
    std::cout << "GSC1 · " << backend << " · " << f.width << " × " << f.height <<
        (f.channels == 4 ? " RGBA8" : " RGB8") << " · " << size << " B · 校验通过\n";
}
// Retry only an allocation-budget failure. Old scratch from a previous
// image may make a smaller legacy frame fail on an otherwise capable GPU.
template<class Release,class Convert>
Bytes retryPixels(Codec& codec,Release release,Convert convert) {
    Bytes result;
    try {result=convert();}
    catch(const BudgetError&) {release();result=convert();}
    const auto& ctx=codec.context();
    if(ctx.limit&&ctx.allocated>ctx.limit-ctx.limit/4)release();
    return result;
}
void releasePixelScratch(Codec& codec) {
#ifdef MICA_METAL
    codec.device().discard();
#endif
    codec.releaseScratch();
}
// Stage the entire output tree on the destination volume. Neither a
// failed image nor a competing writer may publish a partial batch.
int batchMain(const std::string& input, const std::string& output, bool packing, bool fast, bool pixelsOnly=false) {
    const auto root = shfile::inputPath(fs::u8path(input));
    auto items = batch::plan(root, [](const fs::path& path) {
        (void)shfile::inputPath(path);
    },[&](const fs::directory_entry& entry)->std::string {
        const auto ext=batch::fold(entry.path().extension().u8string());
        if(packing)return ext==".png"||(!pixelsOnly&&ext==".bmp")?".gsc":"";
        if(ext!=".gsc")return "";
        std::ifstream in(shfile::inputPath(entry.path()),std::ios::binary);
        Byte head[source::headerBytes]{};
        in.read(reinterpret_cast<char*>(head),sizeof(head));
        const size_t n=size_t(in.gcount());
        if(source::exact(head,n)){
            const auto h=source::Header::read(head,n,entry.file_size());
            return h.sourceMarker==source::bmpMarker?".bmp":".png";
        }
        return ".png";
    });
    shfile::Stage stage(fs::u8path(output));
    Codec codec;
    auto load = [](const batch::Item& item) {
        try {
            return read(item.source.u8string(),item.size);
        } catch(const std::exception& e) {
            throw Error(item.source.u8string()+": "+e.what());
        }
    };
    auto save = [&](const batch::Item& item,const Bytes& data) {
        const auto path=stage.dir/item.relative;
        fs::create_directories(path.parent_path());
        shfile::Output out(path,0644);
        out.write(data);out.finish();
    };
    if(packing&&pixelsOnly){
        batch::run(items,load,[&](const batch::Item&,Bytes& data){
            return retryPixels(codec,[&]{releasePixelScratch(codec);},[&]{
                return codec.encodePng(data,fast?Preset::fast:Preset::normal);
            });
        },save);
    } else {
        source::Session original(codec,fast);
        if(packing)for(auto& item:items){
            std::ifstream in(shfile::inputPath(item.source),std::ios::binary);
            Byte head[2]{};
            in.read(reinterpret_cast<char*>(head),sizeof(head));
            if(bmp::signature(head,size_t(in.gcount())))item.solitary=true;
        }
        if(!packing)for(auto& item:items){
            std::ifstream in(shfile::inputPath(item.source),std::ios::binary);
            Byte head[source::headerBytes]{};
            in.read(reinterpret_cast<char*>(head),sizeof(head));
            const size_t n=size_t(in.gcount());
            if(source::exact(head,n)){
                const auto h=source::Header::read(head,n,item.size);
                item.budget=std::max(item.size,uintmax_t(h.original));item.rows=h.rows;
                if(h.sourceMarker==source::bmpMarker)item.solitary=true;
            } else {
                // Packed raster size does not bound restored PNG memory.
                // Drain previous writes and do not prefetch the next group.
                item.solitary=true;item.budget=source::maxBatch+1;
            }
        }
        batch::runGrouped(items,source::maxBatch,source::maxRows,load,
            [&](batch::Group g,std::vector<Bytes>& data){
                try {
                    if(packing)return original.encode(data);
                    if(source::exact(data.front().data(),data.front().size())){
                        // Reject a source whose marker changed after output
                        // extension planning, even when its length stayed the same.
                        for(size_t j=0;j<data.size();++j){
                            const auto h=source::Header::read(data[j].data(),data[j].size(),data[j].size());
                            const bool wantsBmp=items[g.begin+j].relative.extension()==".bmp";
                            check(wantsBmp==(h.sourceMarker==source::bmpMarker),"Batch GSC source type changed");
                        }
                        return original.decode(data);
                    }
                    check(data.size()==1&&items[g.begin].relative.extension()==".png","Invalid legacy GSC batch");
                    std::vector<Bytes> legacy;
                    legacy.push_back(retryPixels(codec,[&]{original.release();},[&]{
                        return codec.decodePng(data.front());
                    }));
                    return legacy;
                } catch(const std::exception& e) {
                    throw Error(items[g.begin].source.u8string()+": "+e.what());
                }
            },save);
    }
    stage.commit(stage.dir);
    std::cout << "GSC1 · " << backend << " · " << items.size()
              << (packing ? " images packed" : " images unpacked") << '\n';
    return 0;
}
#endif
}

#ifdef MICA_METAL
std::optional<int> route(int argc, const char* const* argv) {
    try {
        return route({argv, argv + argc});
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif

std::optional<int> route(const std::vector<std::string>& args) {
    if (args.size() < 2) return {};
    const auto& op = args[1];
#ifdef MICA_CUDA
    if (args.size() == 2 && op == "--cuda-check") return selfTest();
    if (args.size() == 2 && op == "--cuda-devices") {
        Context ctx;
        std::cout << "CUDA driver " << ctx.version << '\n';
        for (auto& d : ctx.cards) {
            std::cout << d.ordinal << "  " << d.name << "  sm_" << d.sm();
            if (!d.supported()) std::cout << " (unsupported)";
            else if (int target = d.binary()) std::cout << " (cubin sm_" << target << ')';
            else std::cout << " (PTX compute_75)";
            std::cout << '\n';
        }
        return 0;
    }
#endif
    if (args.size() == 2 && (op == "--help" || op == "-h")) {
#ifdef MICA_CUDA
        std::cout << "NVIDIA CUDA · 试验版 · 需计算能力 7.5+，MICA_CUDA_DEVICE 指定设备序号\n"
#ifdef MICA_ARCHIVE
                     "  shpack --cuda-devices | --cuda-check\n";
#else
                     "  shc --cuda-devices | --cuda-check\n";
#endif
#else
        std::cout << "Apple silicon · Metal · 试验版\n";
#endif
#ifdef MICA_ARCHIVE
        std::cout << "  shpack pack " << packFlag << " [--fast] [--jobs N] [--progress] OUT.gsa PATH...\n"
                     "  --fast 减少低收益图片试压，可能稍大，仍逐文件校验。\n"
                     "  shpack list|info|verify IN.gsa\n"
                     "  shpack unpack IN.gsa NEWDIR [条目]\n"
                     "  GSA1 按字节还原文件。旧 SHPACK1 命令不变。\n\n";
#else
        std::cout << "  shc pack gsc1 [--fast] [--pixels] INPUT.png|INPUT.bmp OUT.gsc\n"
                     "  shc pack gsc1 [--fast] [--pixels] --batch INPUTDIR NEWDIR\n"
                     "  shc info|verify IN.gsc\n"
                     "  shc unpack IN.gsc OUT.png|OUT.bmp\n"
                     "  shc unpack --batch INPUTDIR NEWDIR\n"
                     "  GSC1 默认逐字节恢复 PNG / 24-32 bit BI_RGB BMP 原件；--pixels 选择旧式像素码流。多文件归档请用 shpack pack "
                  << packFlag << "。\n\n";
#endif
        return {};
    }
#ifdef MICA_ARCHIVE
    if (args.size() < 3) return {};
    if (op == "info" || op == "list") {
        if (signature(args.back(), "GSA1")) return archiveMain(args);
    } else if (op == "pack" || op == "unpack" || op == "verify") {
        size_t i = 2;
        while (i < args.size() && args[i].rfind("--", 0) == 0) {
            const auto& flag = args[i++];
            if (flag == "--") break;
            if (flag == packFlag) return archiveMain(args);
            if (flag == "--jobs" || flag == "--codec" || flag == "--budget") ++i;
        }
        if (op != "pack" && i < args.size() && signature(args[i], "GSA1")) return archiveMain(args);
    }
#else
    if (op == "pack" && args.size() >= 3 && args[2] == "gsc1") {
        size_t i = 3;
        bool fast = false, many = false, pixelsOnly = false;
        while (i < args.size() && args[i].rfind("--", 0) == 0) {
            const auto& flag = args[i++];
            if (flag == "--") break;
            if (flag == "--fast" && !fast) fast = true;
            else if (flag == "--batch" && !many) many = true;
            else if (flag == "--pixels" && !pixelsOnly) pixelsOnly = true;
            else throw Error("Unknown or repeated GSC1 option: " + flag);
        }
        check(args.size() == i + 2, "Usage: shc pack gsc1 [--fast] [--pixels] [--batch] INPUT OUTPUT");
        if (many) return batchMain(args[i], args[i+1], true, fast,pixelsOnly);
        auto file = read(args[i]);
        Codec codec;
        Bytes stream;
        if(pixelsOnly){
            check(!bmp::signature(file.data(),file.size()),"--pixels applies to PNG only");
            stream=codec.encodePng(file,fast?Preset::fast:Preset::normal);
        }
        else {
            source::Session original(codec,fast);
            std::vector<Bytes> files;files.push_back(std::move(file));
            auto encoded=original.encode(files);stream=std::move(encoded.front());
        }
        shfile::writeNew(fs::u8path(args.back()),stream);
        if(source::exact(stream.data(),stream.size())){
            const auto h=source::Header::read(stream.data(),stream.size(),stream.size());
            std::cout<<"GSC1 · "<<backend<<" · "<<h.width<<" × "<<h.height
                     <<" · 原件 SHA-256 校验通过 · "<<h.original<<" → "<<stream.size()<<" B\n";
        }else describe(Frame::readImageFile(stream.data(),stream.size()),stream.size());
        return 0;
    }
    const bool unpack = op == "unpack";
    if (unpack) {
        const size_t i = args.size() > 2 && args[2] == "gsc1" ? 3 : 2;
        if (i < args.size() && args[i] == "--batch") {
            check(args.size() == i + 3, "Usage: shc unpack --batch INPUTDIR NEWDIR");
            return batchMain(args[i+1], args[i+2], false, false);
        }
    }
    if (unpack || op == "info" || op == "verify") {
        const size_t pos = args.size() == size_t(unpack ? 5 : 4) && args[2] == "gsc1" ? 3 : 2;
        if (args.size() != pos + (unpack ? 2 : 1)) return {};
        if (pos == 2 && !signature(args[2], "GSC1")) return {};
        auto stream = read(args[pos]);
        if(source::exact(stream.data(),stream.size())){
            const auto h=source::Header::read(stream.data(),stream.size(),stream.size());
            Codec codec;
            source::Session original(codec);
            std::vector<Bytes> frames;frames.push_back(std::move(stream));
            auto decoded=original.decode(frames);auto data=std::move(decoded.front());
            if(unpack)shfile::writeNew(fs::u8path(args[pos+1]),data);
            std::cout<<"GSC1 · "<<backend<<" · "<<h.width<<" × "<<h.height
                     <<" · 原件 SHA-256 校验通过 · "<<h.original<<" B\n";
            return 0;
        }
        auto f = Frame::readImageFile(stream.data(), stream.size());
        check(f.mode != Frame::bytes, "Expected a GSC1 pixel stream");
        Codec codec;
        if (unpack) {
            auto image = codec.decodePng(stream);
            shfile::writeNew(fs::u8path(args[pos+1]), image);
        } else codec.verify(stream.data(), stream.size());
        describe(f, stream.size());
        return 0;
    }
#endif
    return {};
}
}
