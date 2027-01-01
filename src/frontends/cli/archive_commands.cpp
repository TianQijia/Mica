#include "commands.hpp"
#include "archive_output.hpp"
#include "../../engine/archive/container/progress.hpp"
#include "../../engine/archive/container/validation.hpp"
#include "../../engine/common/image_limits.hpp"
#include "../../engine/gpu/common/gpu.hpp"
#include "../../engine/image/input/convert.hpp"
#ifdef _WIN32
#include "../../engine/gpu/d3d11/gpu_windows.hpp"
#endif
#include <charconv>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace shp {
// Also used by GSA1 to validate the shared --jobs option.
unsigned number(const std::string& arg,unsigned limit){
    unsigned v=0;
    const char* end=arg.data()+arg.size();
    auto r=std::from_chars(arg.data(),end,v);
    if(r.ec!=std::errc()||r.ptr!=end||!v||v>limit)
        throw std::runtime_error("请输入 1 到 "+std::to_string(limit)+" 的整数");
    return v;
}
}

namespace {
shmode::Id pixelMode(const std::string& name){
    const int id=shmode::parse(name);
    if(id<0)shp::fail("未知的像素编码："+name+"。请用 shpack --codecs 查看");
    return shmode::Id(id);
}

void usage(){
    std::cout<<"Mica Archive " MICA_VERSION " · .shpack\n"
          "  shpack --formats | --codecs | --limits | --gpu-features\n"
#ifdef _WIN32
          "  shpack --devices   列出 Direct3D 设备。可设置 MICA_GPU=auto|nvidia|amd|intel|cpu|设备编号\n"
#endif
          "  shpack pack [--jobs N] [--codec MODE] [--progress] [--fast|--max [--budget SEC]|--force-shc] [--cpu|--gpu] [--gpu-zstd] [--independent|--no-dict|--dict-only] OUT.shpack PATH...\n"
          "  shpack optimize [--jobs N] IN.shpack OUT.shpack [--cross-image] [--codec MODE] [--fast|--max [--budget SEC]] [--cpu|--gpu] [--progress]\n"
          "  shpack list [--tsv] FILE.shpack\n  shpack info FILE.shpack\n  shpack verify [--jobs N] [--progress] FILE.shpack\n"
          "  shpack unpack [--jobs N] [--progress] FILE.shpack NEWDIR [单个条目或目录]\n"
          "  64 位版本在内存充足时支持 16K。用 --limits 查看实际预算。内存不足时打包保留原文件。\n"
          "  默认智能均衡。--max 极致压图，额外试压预算 1–86400 秒，默认 60 秒。--fast 极致快速。\n"
          "  --codec 可手选编码，详见 --codecs。--fast 不重编码。\n"
          "  智能均衡抽样比较 SPD1、FUS1、DIC1、HUE1、VIV1 和 TUR1，选编解码合计最快的。--max 从双路选优开始。\n"
          "  --jobs N 分配 1–8 个并行归档任务，默认取逻辑处理器数的一半，最少 1、最多 6。计时不含基础编码、校验，单次试压完成后再检查预算。\n"
          "  打包跳过各级 .DS_Store。--force-shc 强制重编码，可能增大。优化保留旧包全部条目并另存。\n"
          "  --independent 先独立并行归档；optimize --cross-image 可另存跨图层和字典优化包，只在整体更小时采用。\n";
}
}

int shpack_main(int argc,char** argv){
    using namespace shp;
    namespace fs=std::filesystem;
    using std::string;
    using std::vector;
    try{
        if(argc<2||string(argv[1])=="--help"){usage();return 0;}
        string op=argv[1];
#ifdef _WIN32
        if(op=="--devices"&&argc==2){std::cout<<gpuDevices()<<"\n";return 0;}
#endif
        if(op=="--limits"&&argc==2){std::cout<<shlimit::summary()<<"\n";return 0;}
        if(op=="--gpu-features"&&argc==2){
            // The AppKit client asks its bundled CLI which optional paths
            // are built and have a usable device. CPU-only builds return no tokens.
            if(*gpuDevice()){
                for(auto& m:shmode::choices)if(m.gpu())std::cout<<m.command<<" ";
                std::cout<<"delta";
#if defined(SHP_ZSTD_METAL) || defined(SHP_ZSTD_D3D11)
                std::cout<<" gpu-zstd";
#endif
            }
            std::cout<<"\n";return 0;
        }
        if(op=="--codecs"&&argc==2){
            std::cout<<"像素编码 · 单图 shc pack 和归档器共用\n";
            for(auto& m:shmode::choices){
                std::cout<<"  "<<m.command<<"  "<<m.label;
                if(m.id!=shmode::Auto)std::cout<<(m.gpu()?" · GPU":" · CPU");
                std::cout<<"\n";
            }
            std::cout<<"  gpu / fastgpu / gpufit 也可写作 metal / fastmetal / metalfit。\n"
                "  新增像素码流需 Archive 1.6。--fast 可生成兼容旧版的普通文件归档。\n"
                "  采用 JXL1 或 WBP1 的包需要 Archive 1.4 或更高版本。\n"
                "归档专用记录 · 解压时按原文件字节恢复\n"
                "  SHC-IMG1  像素码流、可选透明度及原文件修正数据\n"
                "  SHC-RGBA 像素码流及透明 PNG 的 A1 配方\n"
                "  SHC-JPG1 JER1 无损 JPEG 系数流\n"
                "  SHC-JGR1 JPEG 九宫格母图引用\n"
                "  layers / tiles  图层合成或像素块引用\n"
                "普通文件 · store 原样存储，zstd 压缩，alias 重复内容引用\n";
            return 0;
        }
        if(op=="--formats"&&argc==2){
            const auto& names=imageExtensions();
            for(size_t i=0;i<names.size();i++)std::cout<<(i?" ":"")<<names[i];
            std::cout<<"\n";return 0;
        }
        if(op=="--version"&&argc==2){std::cout<<"Mica Archive " MICA_VERSION "\n";return 0;}
        if(op=="pack"||op=="optimize"){
            Options opts;
            bool flags=true,budgetSet=false;
            vector<fs::path> inputs;
            for(int i=2;i<argc;++i){
                string flag=argv[i];
                if(!flags||flag.rfind("--",0)!=0){
                    inputs.emplace_back(fs::u8path(flag));
                    if(op=="pack")flags=false;
                    continue;
                }
                if(flag=="--"){flags=false;continue;}
                if(flag=="--codec"){
                    require(++i<argc,"缺少像素编码");
                    opts.codec=pixelMode(argv[i]);
                    continue;
                }
                if(flag=="--jobs"||flag=="--budget"){
                    require(++i<argc,"缺少数值："+flag);
                    if(flag=="--jobs")opts.jobs=number(argv[i],shjobs::limit);
                    else{opts.seconds=number(argv[i],86400);budgetSet=true;}
                    continue;
                }
                if(flag=="--max"){opts.maximum=true;continue;}
                if(flag=="--fast")opts.fast=true;
                else if(flag=="--force-shc")opts.forceShc=true;
                else if(flag=="--progress")progress.enable();
                else if(flag=="--cpu")opts.gpu=false;
                else if(flag=="--gpu-zstd"){
#if defined(SHP_ZSTD_METAL) || defined(SHP_ZSTD_D3D11)
                    opts.gpuZstd=true;
#else
                    fail("此构建未启用 GPU Zstd");
#endif
                }
                else if(flag=="--gpu"){require(*gpuDevice(),"没有可用的 GPU");opts.gpu=true;}
                else if(flag=="--cross-image"){require(op=="optimize","--cross-image 仅用于二次优化");opts.crossImage=true;}
                else if(flag=="--independent")opts.layers=opts.dict=false;
                else if(flag=="--no-dict")opts.dict=false;
                else if(flag=="--dict-only")opts.layers=false;
                else fail("未知选项："+flag);
            }
            require(int(opts.forceShc)+opts.fast+opts.maximum<=1,"仅可选择一种归档模式");
            require(!opts.fast||opts.codec==shmode::Auto,"--fast 不能指定像素编码");
            require(!opts.crossImage||(!opts.fast&&!opts.maximum&&opts.codec==shmode::Auto&&(opts.layers||opts.dict)),
                    "--cross-image 需使用独立的跨图优化档，不与 --fast、--max、--codec 或 --independent 同用");
            require(opts.maximum||!budgetSet,"--budget 需与 --max 同用");
            require(!shmode::get(opts.codec).gpu()||(opts.gpu&&*gpuDevice()),string(shmode::get(opts.codec).command)+" 需要可用的 GPU，不能与 --cpu 同用");
            require(!opts.gpuZstd||(opts.gpu&&*gpuDevice()),"GPU Zstd 需要可用的 GPU");
            if(op=="optimize"){
                require(!opts.forceShc&&inputs.size()==2,"请指定原包和另存的新包，优化不接受强制重编码");
                cli::printReport(optimize(inputs[0],inputs[1],opts),opts);return 0;
            }
            require(inputs.size()>=2,"请提供归档文件和源路径");
            auto dest=inputs.front();inputs.erase(inputs.begin());
            cli::printReport(pack(dest,inputs,opts),opts);return 0;
        }
        if(op=="unpack"||op=="verify"){
            int i=2;
            auto jobs=shjobs::automatic();
            while(i<argc&&string(argv[i]).rfind("--",0)==0){
                string flag=argv[i++];
                if(flag=="--progress")progress.enable();
                else if(flag=="--jobs"&&i<argc)jobs=number(argv[i++],shjobs::limit);
                else if(flag=="--")break;
                else fail("未知选项或缺少数值："+flag);
            }
            progress.phase(0,"读取归档目录");
            if(op=="unpack"&&(argc-i==2||argc-i==3)){
                require(*argv[i+1]&&(argc-i==2||*argv[i+2]),"输出目录或条目不能为空");
                const auto count=unpack(fs::u8path(argv[i]),fs::u8path(argv[i+1]),argc-i==3?argv[i+2]:"",jobs);
                std::cout<<"解压并校验通过 · "<<count<<" 个文件\n";
                return 0;
            }
            if(op=="verify"&&argc-i==1){
                const auto count=verify(fs::u8path(argv[i]),jobs);
                std::cout<<"全部内容校验通过 · "<<count<<" 个文件\n";
                return 0;
            }
        }
        if(argc==3&&(op=="info"||op=="list")){
            cli::listArchive(fs::u8path(argv[2]),op=="info"?cli::Listing::Json:cli::Listing::Text);return 0;
        }
        if(argc==4&&op=="list"&&string(argv[2])=="--tsv"){
            cli::listArchive(fs::u8path(argv[3]),cli::Listing::Tsv);return 0;
        }
        usage();return 2;
    }catch(const std::exception& err){
        progress.finishLine();
        std::cerr<<"Mica Archive · "<<err.what()<<"\n";return 1;
    }
}
