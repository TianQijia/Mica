#include "gsc_commands.hpp"
#ifndef MICA_ARCHIVE
#include "gsc_batch.hpp"
#include "../../engine/gpu/common/formats/gsc_source.hpp"
#include "../../engine/gpu/common/formats/gsc_common_source.hpp"
#include "../../engine/gpu/common/formats/bmp_layout.hpp"
#include "../../engine/common/image_limits.hpp"
#include "../../engine/archive/container/jobs.hpp"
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
unsigned batchJobs(const std::string& value){
    check(!value.empty()&&value.size()<=2,"Invalid GSC batch jobs");
    unsigned jobs=0;
    for(char c:value){check(c>='0'&&c<='9',"Invalid GSC batch jobs");jobs=jobs*10+unsigned(c-'0');}
    check(jobs&&jobs<=shjobs::limit,"GSC batch jobs must be 1 to 8");return jobs;
}
// Stage the entire output tree on the destination volume. Neither a
// failed image nor a competing writer may publish a partial batch.
int batchMain(const std::string& input, const std::string& output, bool packing, bool fast, bool pixelsOnly=false,unsigned jobs=shjobs::automatic()) {
    const auto root = shfile::inputPath(fs::u8path(input));
    auto items = batch::plan(root, [](const fs::path& path) {
        (void)shfile::inputPath(path);
    },[&](const fs::directory_entry& entry)->std::optional<std::string> {
        const auto originalExt=entry.path().extension().u8string();
        const auto ext=batch::fold(originalExt);
        if(packing){
            if(ext==".png"||(!pixelsOnly&&ext==".bmp"))return ".gsc";
            if(!pixelsOnly&&image_source::supportedExtension(ext))return originalExt+".gsc";
            return std::nullopt;
        }
        if(ext!=".gsc")return std::nullopt;
        std::ifstream in(shfile::inputPath(entry.path()),std::ios::binary);
        Byte head[source::headerBytes]{};
        in.read(reinterpret_cast<char*>(head),sizeof(head));
        const size_t n=size_t(in.gcount());
        if(source::exact(head,n)){
            const auto h=source::Header::read(head,n,entry.file_size());
            if(h.sourceMarker==source::imageMarker||h.sourceMarker==source::tiffMarker){
                const auto ext=batch::fold(entry.path().stem().extension().u8string());
                const U kind=h.sourceMarker==source::tiffMarker?U(image_source::tiff):h.format;
                if(image_source::matchesExtension(kind,ext))return std::string{}; // remove .gsc
            }
            return source::sourceExtension(h);
        }
        return ".png";
    });
    shfile::Stage stage(fs::u8path(output));
    std::unique_ptr<Codec> device;
    std::unique_ptr<source::Session> session;
    auto gpu=[&]() -> Codec& {if(!device)device=std::make_unique<Codec>();return *device;};
    auto original=[&]() -> source::Session& {
        if(!session)session=std::make_unique<source::Session>(gpu(),fast);
        return *session;
    };
    auto load = [](const batch::Item& item) {
        try {
            return read(item.source.u8string(),item.size);
        } catch(const std::exception& e) {
            throw Error(item.source.u8string()+": "+e.what());
        }
    };
    std::array<size_t,6> methods{};
    auto save = [&](const batch::Item& item,const Bytes& data) {
        if(packing&&source::exact(data.data(),data.size())){
            const auto h=source::Header::read(data.data(),data.size(),data.size());
            ++methods.at(h.method);
        }
        const auto path=stage.dir/item.relative;
        fs::create_directories(path.parent_path());
        shfile::Output out(path,0644);
        out.write(data);out.finish();
    };
    if(packing&&pixelsOnly){
        batch::run(items,jobs,load,[&](const batch::Item&,Bytes& data){
            auto& codec=gpu();
            return retryPixels(codec,[&]{releasePixelScratch(codec);},[&]{
                return codec.encodePng(data,fast?Preset::fast:Preset::normal);
            });
        },save);
    } else {
        std::vector<bool> tiffItems(items.size(),false);
        if(packing)for(size_t j=0;j<items.size();++j){
            auto& item=items[j];
            std::ifstream in(shfile::inputPath(item.source),std::ios::binary);
            Byte head[256]{};
            in.read(reinterpret_cast<char*>(head),sizeof(head));
            const size_t n=size_t(in.gcount());
            item.cpuOnly=image_source::detect(head,n)!=image_source::unknown||
                image_source::supportedExtension(batch::fold(item.source.extension().u8string()));
            tiffItems[j]=tiff::signature(head,n)&&item.size<=tiff::maxSource;
            if(bmp::signature(head,n)||item.cpuOnly)item.solitary=true;
        }
        if(!packing)for(size_t j=0;j<items.size();++j){
            auto& item=items[j];
            std::ifstream in(shfile::inputPath(item.source),std::ios::binary);
            Byte head[source::headerBytes]{};
            in.read(reinterpret_cast<char*>(head),sizeof(head));
            const size_t n=size_t(in.gcount());
            if(source::exact(head,n)){
                const auto h=source::Header::read(head,n,item.size);
                item.budget=std::max(item.size,uintmax_t(h.original));item.rows=h.rows;
                if(h.sourceMarker!=source::marker)item.solitary=true;
                tiffItems[j]=h.sourceMarker==source::tiffMarker;
                item.cpuOnly=h.sourceMarker==source::imageMarker||tiffItems[j];
            } else {
                // Packed raster size does not bound restored PNG memory.
                // Drain previous writes and do not prefetch the next group.
                item.solitary=true;item.budget=source::maxBatch+1;
            }
        }
        auto checkSourceType=[&](batch::Group g,const std::vector<Bytes>& data){
            for(size_t j=0;j<data.size();++j){
                const auto h=source::Header::read(data[j].data(),data[j].size(),data[j].size());
                const auto ext=batch::fold(items[g.begin+j].relative.extension().u8string());
                const bool compatible=h.sourceMarker==source::imageMarker?
                    image_source::matchesExtension(h.format,ext):h.sourceMarker==source::tiffMarker?
                    image_source::matchesExtension(image_source::tiff,ext):ext==source::sourceExtension(h);
                check(compatible,"Batch GSC source type changed");
            }
        };
        auto cpuConvert=[&](batch::Group g,std::vector<Bytes>& data){
            try{
                check(data.size()==1&&items[g.begin].cpuOnly,"Invalid CPU source group");
                Bytes output;
                if(packing){
                    const auto kind=image_source::detect(data.front().data(),data.front().size());
                    const auto ext=batch::fold(items[g.begin].source.extension().u8string());
                    check(image_source::matchesExtension(kind,ext),"Image source signature does not match extension");
                    output=source::encodeCommonImage(data.front(),fast);
                    check(!output.empty(),"Image source type changed during encoding");
                }else{
                    checkSourceType(g,data);
                    output=source::decodeCommonImage(data.front());
                }
                std::vector<Bytes> result;result.push_back(std::move(output));return result;
            }catch(const std::exception& e){throw Error(items[g.begin].source.u8string()+": "+e.what());}
        };
        auto deviceConvert=[&](batch::Group g,std::vector<Bytes>& data){
            try{
                check(!items[g.begin].cpuOnly,"CPU image source dispatched on GPU owner");
                if(packing)return original().encode(data);
                if(source::exact(data.front().data(),data.front().size())){
                    checkSourceType(g,data);
                    for(const auto& f:data){
                        const auto h=source::Header::read(f.data(),f.size(),f.size());
                        check(h.sourceMarker!=source::imageMarker,"CPU image source changed after planning");
                    }
                    return original().decode(data);
                }
                check(data.size()==1&&items[g.begin].relative.extension()==".png","Invalid legacy GSC batch");
                auto& codec=gpu();
                std::vector<Bytes> legacy;
                legacy.push_back(retryPixels(codec,[&]{if(session)session->release();else releasePixelScratch(codec);},[&]{
                    return codec.decodePng(data.front());
                }));
                return legacy;
            }catch(const std::exception& e){throw Error(items[g.begin].source.u8string()+": "+e.what());}
        };
        if(std::any_of(tiffItems.begin(),tiffItems.end(),[](bool b){return b;})){
            // TIFF is CPU-prepared even when it then needs a GPU. Unsupported
            // or malformed classic TIFF can be stored by the CPU lane without
            // initializing a device. The writer verifies restored originals.
            const auto groups=batch::groups(items,source::maxBatch,source::maxRows);
            using Buffers=std::vector<Bytes>;
            struct Packet{
                Buffers data;
                std::optional<source::TiffPrepared> tiff;
                std::optional<source::TiffReplay> replay;
                bool store=false;
            };
            auto readGroup=[&](size_t i){
                const auto g=groups[i];Packet packet;
                packet.data.reserve(g.end-g.begin);
                for(size_t j=g.begin;j<g.end;++j)packet.data.push_back(load(items[j]));
                return packet;
            };
            auto cpu=[&](size_t i){
                auto packet=readGroup(i);const auto g=groups[i];
                if(!tiffItems[g.begin]){
                    packet.data=cpuConvert(g,packet.data);return packet;
                }
                check(packet.data.size()==1,"TIFF requires an independent source group");
                if(packing){
                    const auto kind=image_source::detect(packet.data.front().data(),packet.data.front().size());
                    check(kind==image_source::tiff&&image_source::matchesExtension(kind,
                          batch::fold(items[g.begin].source.extension().u8string())),"TIFF source type changed during encoding");
                    packet.tiff=source::prepareTiff(packet.data.front());
                    if(!packet.tiff)packet.data=cpuConvert(g,packet.data);
                }else{
                    checkSourceType(g,packet.data);
                    packet.replay=source::inspectTiffRecipe(packet.data.front());
                }
                return packet;
            };
            auto device=[&](size_t i,std::optional<Packet> prior){
                check(bool(prior),"GSC device packet was not prepared");
                auto packet=std::move(*prior);
                if(packet.tiff){
                    auto encoded=original().encodeTiff(packet.data.front(),*packet.tiff);
                    if(encoded.empty())packet.store=true;
                    else packet.data.front()=std::move(encoded);
                }else if(packet.replay){
                    packet.data.front()=original().decodeTiff(packet.data.front(),*packet.replay);
                }else packet.data=deviceConvert(groups[i],packet.data);
                return packet;
            };
            const size_t cap=mixed::budget(shlimit::budgetBytes());
            const auto stats=mixed::runPrepared(groups.size(),jobs,cap,
                [&](size_t i){const auto g=groups[i];return g.end==g.begin+1&&items[g.begin].cpuOnly;},
                [&](size_t i){const auto g=groups[i];const size_t bytes=4ull*g.bytes+g.rows+(1u<<20);
                    return g.bytes>source::maxBatch||g.rows>source::maxRows?std::max(bytes,cap+1):bytes;},
                cpu,readGroup,device,[](const Packet& p){return bool(p.tiff)||bool(p.replay);},
                [&](size_t i,Packet packet){
                    const auto g=groups[i];
                    if(packet.tiff)packet.data.front()=packet.store?source::storeTiffFallback(packet.data.front(),*packet.tiff):
                        source::finishTiffRecipe(*packet.tiff,packet.data.front());
                    if(packet.replay)source::validateTiffOriginal(packet.data.front(),*packet.replay);
                    check(packet.data.size()==g.end-g.begin,"Invalid GSC TIFF batch count");
                    for(size_t j=g.begin;j<g.end;++j)save(items[j],packet.data[j-g.begin]);
                });
            mixed::report(packing?"gsc-pack":"gsc-unpack",stats);
        }else if(std::any_of(items.begin(),items.end(),[](const batch::Item& item){return item.cpuOnly;})){
            const auto stats=batch::runGroupedMixed(items,source::maxBatch,source::maxRows,jobs,
                mixed::budget(shlimit::budgetBytes()),load,cpuConvert,deviceConvert,save);
            mixed::report(packing?"gsc-pack":"gsc-unpack",stats);
        }else batch::runGrouped(items,source::maxBatch,source::maxRows,jobs,load,deviceConvert,save);
    }
    stage.commit(stage.dir);
    std::cout << "GSC1 · " << items.size()
              << (packing ? " images packed" : " images unpacked");
    if(packing&&!pixelsOnly)std::cout<<" · GPU recipes/bytes "<<(methods[source::recipe]+methods[source::bytes]+methods[source::bmpRaster]+methods[source::tiffRaster])
        <<" · JER1-CPU "<<methods[source::jpegCpu]<<" · store-original "<<methods[source::raw];
    std::cout<<'\n';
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
        std::cout << "  shpack pack " << packFlag << " [--fast|--cpu-jpeg] [--jobs N] [--progress] OUT.gsa PATH...\n"
                     "  --fast 减少低收益图片试压，可能稍大，仍逐文件校验。--cpu-jpeg 可选 CPU 深度 JPEG 压缩。\n"
                     "  shpack list|info|verify IN.gsa\n"
                     "  shpack unpack IN.gsa NEWDIR [条目]\n"
                     "  GSA1 按字节还原文件。旧 SHPACK1 命令不变。\n\n";
#else
        std::cout << "  shc pack gsc1 [--fast] [--pixels] INPUT_IMAGE OUT.gsc\n"
                     "  shc pack gsc1 [--fast] [--pixels] --batch [--jobs N] INPUTDIR NEWDIR\n"
                     "  shc info|verify IN.gsc\n"
                     "  shc unpack IN.gsc OUT_IMAGE\n"
                     "  shc unpack --batch [--jobs N] INPUTDIR NEWDIR\n"
                     "  GSC1 默认逐字节恢复原件：PNG/BMP/TIFF GPU（支持的原件），JPEG JER1-CPU 或 store-original；其他常见图片 store-original。--pixels 仅 PNG。多文件归档请用 shpack pack "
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
        bool fast = false, many = false, pixelsOnly = false,explicitJobs=false;
        unsigned jobs=shjobs::automatic();
        while (i < args.size() && args[i].rfind("--", 0) == 0) {
            const auto& flag = args[i++];
            if (flag == "--") break;
            if (flag == "--fast" && !fast) fast = true;
            else if (flag == "--batch" && !many) many = true;
            else if (flag == "--pixels" && !pixelsOnly) pixelsOnly = true;
            else if(flag=="--jobs"&&!explicitJobs&&i<args.size()){jobs=batchJobs(args[i++]);explicitJobs=true;}
            else throw Error("Unknown or repeated GSC1 option: " + flag);
        }
        check(args.size() == i + 2, "Usage: shc pack gsc1 [--fast] [--pixels] [--batch] INPUT OUTPUT");
        if (many) return batchMain(args[i], args[i+1], true, fast,pixelsOnly,jobs);
        check(!explicitJobs,"--jobs applies to batch mode only");
        auto file = read(args[i]);
        Bytes stream;
        if(pixelsOnly){
            Codec codec;
            check(!bmp::signature(file.data(),file.size())&&image_source::detect(file.data(),file.size())==image_source::unknown,"--pixels applies to PNG only");
            stream=codec.encodePng(file,fast?Preset::fast:Preset::normal);
        }
        else {
            if(tiff::signature(file.data(),file.size())){
                if(auto prepared=source::prepareTiff(file)){
                    Codec codec;source::Session original(codec,fast);
                    auto frame=original.encodeTiff(file,*prepared);
                    stream=frame.empty()?source::storeTiffFallback(file,*prepared):source::finishTiffRecipe(*prepared,frame);
                }
            }
            if(stream.empty())stream=source::encodeCommonImage(file,fast);
            if(stream.empty()){
            Codec codec;source::Session original(codec,fast);
            std::vector<Bytes> files;files.push_back(std::move(file));
            auto encoded=original.encode(files);stream=std::move(encoded.front());
            }
        }
        shfile::writeNew(fs::u8path(args.back()),stream);
        if(source::exact(stream.data(),stream.size())){
            const auto h=source::Header::read(stream.data(),stream.size(),stream.size());
            std::cout<<"GSC1 · "<<source::methodName(h)<<" · "<<source::sourceExtension(h)
                     <<" · 原件 SHA-256 校验通过 · "<<h.original<<" → "<<stream.size()<<" B\n";
        }else describe(Frame::readImageFile(stream.data(),stream.size()),stream.size());
        return 0;
    }
    const bool unpack = op == "unpack";
    if (unpack) {
        const size_t i = args.size() > 2 && args[2] == "gsc1" ? 3 : 2;
        if (i < args.size() && args[i] == "--batch") {
            size_t pos=i+1;unsigned jobs=shjobs::automatic();
            if(pos<args.size()&&args[pos]=="--jobs"){
                check(pos+1<args.size(),"Missing batch jobs");jobs=batchJobs(args[pos+1]);pos+=2;
            }
            check(args.size()==pos+2,"Usage: shc unpack --batch [--jobs N] INPUTDIR NEWDIR");
            return batchMain(args[pos],args[pos+1],false,false,false,jobs);
        }
    }
    if (unpack || op == "info" || op == "verify") {
        const size_t pos = args.size() == size_t(unpack ? 5 : 4) && args[2] == "gsc1" ? 3 : 2;
        if (args.size() != pos + (unpack ? 2 : 1)) return {};
        if (pos == 2 && !signature(args[2], "GSC1")) return {};
        auto stream = read(args[pos]);
        if(source::exact(stream.data(),stream.size())){
            const auto h=source::Header::read(stream.data(),stream.size(),stream.size());
            Bytes data;
            if(h.sourceMarker==source::imageMarker)data=source::decodeCommonImage(stream);
            else if(h.sourceMarker==source::tiffMarker){
                const auto plan=source::inspectTiffRecipe(stream);
                Codec codec;source::Session original(codec);
                data=original.decodeTiff(stream,plan);
                source::validateTiffOriginal(data,plan);
            }else{
                Codec codec;source::Session original(codec);
                std::vector<Bytes> frames;frames.push_back(std::move(stream));
                auto decoded=original.decode(frames);data=std::move(decoded.front());
            }
            if(unpack)shfile::writeNew(fs::u8path(args[pos+1]),data);
            std::cout<<"GSC1 · "<<source::methodName(h)<<" · "<<source::sourceExtension(h)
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
