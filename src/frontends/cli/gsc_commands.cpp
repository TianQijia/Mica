#include "gsc_commands.hpp"
#include "gsc_backend.hpp"
#ifndef MICA_ARCHIVE
#include "../../engine/gpu/common/formats/gsc_viewer.hpp"
#ifdef MICA_UNIFIED
#include "viewer_terminal.hpp"
#endif
#include "../../engine/gpu/common/formats/gsc_common_source.hpp"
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
    Codec codec(Backend::cuda);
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
void describe(const ImageResult& result, bool packing=false) {
    const auto& f=result.info;
    if (f.hasOriginal()) {
        source::Header h;
        h.method=f.method;
        std::cout<<"GSC1 · "<<source::methodName(h,result.backend==Backend::cpu)
                 <<" · "<<result.extension<<" · 原件 SHA-256 校验通过 · "<<f.original;
        if (packing) std::cout<<" → "<<f.packed;
        std::cout<<" B\n";
        return;
    }
    std::cout<<"GSC1 · "<<backendName(result.backend)<<" · mode="<<f.method;
    if (result.backend==Backend::cpu) {
        std::cout<<" fits="<<result.fits<<" samples="<<result.samples<<" nonzero="<<result.nonzero;
    }
    std::cout<<" · "<<f.width<<" × "<<f.height<<(result.channels==4?" RGBA8":" RGB8")
             <<" · "<<f.packed<<" B · 校验通过\n";
}
unsigned batchJobs(const std::string& value){
    check(!value.empty()&&value.size()<=2,"Invalid GSC jobs");
    unsigned jobs=0;
    for(char c:value){check(c>='0'&&c<='9',"Invalid GSC jobs");jobs=jobs*10+unsigned(c-'0');}
    check(jobs&&jobs<=shjobs::limit,"GSC jobs must be 1 to 8");return jobs;
}
int batchMain(const ReadOptions& options, const std::string& input, const std::string& output,
              bool packing, bool fast=false, bool pixelsOnly=false) {
    const auto mode=pixelsOnly?ImageMode::pixels:ImageMode::original;
    const auto result=packing?packDirectory(fs::u8path(input),fs::u8path(output),options,mode,fast):
                              unpackDirectory(fs::u8path(input),fs::u8path(output),options);
    std::cout<<"GSC1 · "<<result.count<<(packing?" images packed":" images unpacked");
    if (packing && !pixelsOnly) {
        std::cout<<(result.backend==Backend::cpu?" · SPD2 CPU recipes/bytes ":" · GPU recipes/bytes ")
                 <<result.recipes<<" · JER1-CPU "<<result.jpeg<<" · store-original "<<result.stored;
    }
    std::cout<<'\n';
    return 0;
}
#endif
}

std::optional<int> route(int argc, const char* const* argv) {
    try {
        return route({argv, argv + argc});
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

std::optional<int> route(const std::vector<std::string>& input) {
    if (input.size()<2) return {};
    const auto& op=input[1];
    auto args=input;
#ifdef MICA_ARCHIVE
    constexpr auto tool=cli::Tool::archive;
#else
    constexpr auto tool=cli::Tool::studio;
#endif
    cli::Selection selection(args,tool);
#ifdef _WIN32
    // Keep original shc and shpack --devices Direct3D inventory.
    if (op=="--devices") return {};
#endif
    if (op=="devices" || op=="--devices") {
        check(args.size()==2,"Usage: devices [--backend auto|cpu|metal|cuda]");
        return cli::devices(selection.request());
    }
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
                     "  shpack --cuda-devices | --cuda-check\n"
                     "  shpack pack --cuda [--fast|--cpu-jpeg] OUT.gsa PATH...\n";
#else
                     "  shc --cuda-devices | --cuda-check\n";
#endif
#elif defined(MICA_METAL)
        std::cout << "Apple silicon · Metal · 试验版\n";
#ifdef MICA_ARCHIVE
        std::cout << "  shpack pack --metal [--fast|--cpu-jpeg] OUT.gsa PATH...\n";
#endif
#endif
        std::cout << "  devices · GSC1/GSA1 · --backend auto|cpu|metal|cuda · MICA_GPU\n";
#ifdef MICA_ARCHIVE
        std::cout << "  shpack pack --backend auto [--fast|--cpu-jpeg] [--jobs N] [--progress] OUT.gsa PATH...\n"
                     "  --fast 减少低收益图片试压，可能稍大，仍逐文件校验。--cpu-jpeg 可选 CPU 深度 JPEG 压缩。\n"
                     "  shpack list|info|verify IN.gsa\n"
                     "  shpack unpack IN.gsa NEWDIR [条目...]\n"
                     "  GSA1 按字节还原文件。旧 SHPACK1 命令不变。\n\n";
#else
        std::cout << "  shc pack gsc1 [--backend auto|cpu|metal|cuda] [--jobs N] [--fast] [--pixels] INPUT_IMAGE OUT.gsc\n"
                     "  shc pack gsc1 [--backend auto|cpu|metal|cuda] [--fast] [--pixels] --batch [--jobs N] INPUTDIR NEWDIR\n"
                     "  shc info|verify [--backend NAME] [--jobs N] IN.gsc\n"
                     "  shc unpack [--backend NAME] [--jobs N] IN.gsc OUT_IMAGE\n"
                     "  shc unpack --batch [--jobs N] INPUTDIR NEWDIR\n"
                     "  GSC1 默认逐字节恢复原件：PNG/BMP/TIFF（支持的原件），JPEG JER1-CPU 或 store-original；其他常见图片 store-original。--pixels 仅 PNG。多文件归档请用 shpack pack --backend auto。\n\n";
#endif
        return {};
    }
#ifdef MICA_ARCHIVE
    if (args.size() < 3) return {};
    if (op == "info" || op == "list") {
        if (signature(args.back(),"GSA1")) {
            // Index-only operations need no GPU. Explicit backend options
            // still validate availability rather than silently ignoring them.
            if (selection.explicitBackend && *selection.explicitBackend!=Backend::automatic) {
                const auto requested=capability(*selection.explicitBackend,true);
                if (!requested.available)
                    throw Error(std::string(requested.key)+" backend unavailable: "+requested.reason);
            }
            return archiveMain(args,Backend::automatic);
        }
    } else if (op=="pack" || op=="unpack" || op=="verify") {
        const auto i=selection.firstPath;
        if (selection.explicitBackend ||
            (op!="pack" && i<args.size() && signature(args[i],"GSA1")))
            return archiveMain(args,selection.select());
    }
#else
    if (op == "pack" && args.size() >= 3 && args[2] == "gsc1") {
        const Backend selected=selection.select();
        size_t i = 3;
        bool fast = false, many = false, pixelsOnly = false,explicitJobs=false;
#ifdef MICA_UNIFIED
        bool showProgress=false;
#endif
        unsigned jobs=shjobs::automatic();
        while (i < args.size() && args[i].rfind("--", 0) == 0) {
            const auto& flag = args[i++];
            if (flag == "--") break;
            if (flag == "--fast" && !fast) fast = true;
            else if (flag == "--batch" && !many) many = true;
            else if (flag == "--pixels" && !pixelsOnly) pixelsOnly = true;
#ifdef MICA_UNIFIED
            else if (flag == "--progress" && !showProgress) showProgress=true;
#endif
            else if(flag=="--jobs"&&!explicitJobs&&i<args.size()){jobs=batchJobs(args[i++]);explicitJobs=true;}
            else throw Error("Unknown or repeated GSC1 option: " + flag);
        }
        check(args.size() == i + 2, "Usage: shc pack gsc1 [--fast] [--pixels] [--batch] [--jobs N] INPUT OUTPUT");
        ReadOptions options;
        options.backend=selected;
        options.jobs=jobs;
#ifdef MICA_UNIFIED
        subscribeProgress(options,showProgress);
#endif
        if (many) return batchMain(options,args[i],args[i+1],true,fast,pixelsOnly);
        describe(packImage(fs::u8path(args[i]),fs::u8path(args[i+1]),options,
                           pixelsOnly?ImageMode::pixels:ImageMode::original,fast),true);
        return 0;
    }
    const bool unpack = op == "unpack";
    if (unpack || op == "info" || op == "verify") {
        const bool explicitFormat=args.size()>2 && args[2]=="gsc1";
        size_t pos=explicitFormat?3:2;
        bool many=false,explicitJobs=false;
#ifdef MICA_UNIFIED
        bool showProgress=false;
#endif
        unsigned jobs=shjobs::automatic();
        while (pos<args.size() && args[pos].rfind("--",0)==0) {
            const auto& flag=args[pos++];
            if (flag=="--") break;
            if (flag=="--batch" && unpack && !many) many=true;
#ifdef MICA_UNIFIED
            else if (flag=="--progress" && !showProgress && op!="info") showProgress=true;
#endif
            else if (flag=="--jobs" && !explicitJobs && pos<args.size()) {
                jobs=batchJobs(args[pos++]);explicitJobs=true;
            } else {
                if (!many && !explicitFormat && !selection.explicitBackend) return {};
                throw Error("Unknown or repeated GSC1 option: "+flag);
            }
        }
        if (many) check(args.size()==pos+2,"Usage: shc unpack --batch [--jobs N] INPUTDIR NEWDIR");
        if (args.size()!=pos+(unpack?2:1)) return {};
        if (!many && !explicitFormat && !signature(args[pos],"GSC1")) return {};
        ReadOptions options;
        options.backend=selection.select();
        options.jobs=jobs;
#ifdef MICA_UNIFIED
        subscribeProgress(options,showProgress);
#endif
        if (many) return batchMain(options,args[pos],args[pos+1],false);
        const auto path=fs::u8path(args[pos]);
        describe(unpack?unpackImage(path,fs::u8path(args[pos+1]),options):verifyImage(path,options));
        return 0;
    }
#endif
    return {};
}
}
