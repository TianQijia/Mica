#include "commands.hpp"
#include "../../engine/image/services/studio.hpp"
#include "../../engine/image/services/modes.hpp"
#include "../../engine/image/input/convert.hpp"
#include "../../engine/common/image_limits.hpp"
#include <cstdio>
#include <cstring>
#include <exception>

extern "C" int sh_cli(int argc,const char** argv){
    const char* help="Mica Studio " MICA_VERSION R"(
  shc pack   [模式] 图片 输出.shc
  shc unpack [cpu|gpu] 输入.shc 输出.png
  shc verify [cpu|gpu] 输入.shc
  shc info   [cpu|gpu] 图片或档案
  shc --version
  shc --formats
  shc --limits
)"
#ifdef _WIN32
R"(  shc --devices   查看 Direct3D 设备。可设置 MICA_GPU=auto|nvidia|amd|intel|cpu|设备编号
)"
#endif
R"(
默认压缩用 auto，解码自动识别格式，神经网络默认用 cpu。
info 仅检查 SHC 档案结构和文件校验值。完整像素校验请用 verify。
  auto              试压最多 65536 个像素，体积相差 2% 以内时优先选编码更快的
  jxl1 / jxl / jxl7 JXL1  无损 JPEG XL，分别为极速 e1、快速 e3 和高压缩 e7
  webp              WBP1  无损 WebP，单边最多 16383 像素
以上模式可能生成 JXL1 或 WBP1 码流，需要 Studio 1.5 或解码库 1.3 以上。
  fusion            FUS1  动态字典，自动检测适合逐像素无损修正的图像
  vivid             VIV1  GPU 轻量逐图训练，CPU 整数解码
  hue               HUE1  GPU 加权色彩拟合，CPU 整数解码
  speed             SPD1  纯 CPU 轻量拟合
  gpufit            MGD1  GPU 逐图训练，CPU 整数解码与动态字典
  archive           双路归档，自动比较 FUS1 和 QCH1 精细档
  dict              DIC1  仅使用动态颜色字典与逐图拟合
  quick             QCH1  插画均衡回归
  quality           QCH1  插画精细回归
  light             QCH1  插画快速回归
  pro               PRO1  自动比较扫描和通道顺序
  fitted            FIT1  单次逐图拟合，批量作业可优先用
  turbo             TUR1  在线预测，优先编码速度
  prism             PRI1  分区选优，局部回归
  chroma            CHR1  跨通道回归，偏重体积
  dense             DEN1  预测编码，支持白底线稿
  context           CXM   共享条件网络
  fastgpu / fastcpu       PYF1  8 路并行网络
  gpu / cpu               PYM1  基础网络
  兼容旧模式名 metal、fastmetal、metalfit。

输入为单帧 RGB8 或 RGBA8，具体扩展名见 shc --formats。
64 位版本在内存充足时支持 16K。格式上限为单边 32768、总计 268435456 像素。
32 位版本的图像预算最多 1024 MiB，实际像素上限随内存和文件大小降低。
输入和输出文件各限 512 MiB。用 shc --limits 查询当前内存预算。
含透明像素时使用 SRA1，保留全透明位置的 RGB。
逐像素无损，不保留文件结构、ICC、EXIF。不会覆盖同名文件。
)";
    if(argc==2&&!strcmp(argv[1],"--limits")){puts(shlimit::summary().c_str());return 0;}
    if(argc==2&&!strcmp(argv[1],"--formats")){
        bool first=true;
        for(const auto& ext:shp::imageExtensions()){
            printf("%s%s",first?"":" ",ext.c_str());first=false;
        }
        puts("");return 0;
    }
    if(argc==2&&!strcmp(argv[1],"--version")){puts("Mica Studio " MICA_VERSION " (SHC)");return 0;}
    if(argc<=1||(argc==2&&(!strcmp(argv[1],"--help")||!strcmp(argv[1],"-h")))){fputs(help,stdout);return 0;}
    bool pack=!strcmp(argv[1],"pack"), unpack=!strcmp(argv[1],"unpack"), verify=!strcmp(argv[1],"verify"), inspect=!strcmp(argv[1],"info");
    int minArgs=verify||inspect?3:4;
    if(!(pack||unpack||verify||inspect)||argc<minArgs||argc>minArgs+1){fputs(help,stderr);return 2;}
    int mode=pack?shmode::Auto:shmode::PyramidCPU;
    if(argc==minArgs+1) {
        mode=shmode::parse(argv[2]);
        if(mode<0||(!pack&&mode>1)){fprintf(stderr,"无效模式。请运行 shc --help 查看用法。\n");return 2;}
    }
    if(inspect||verify){
        try{
            const auto hd=shstudio::inspect(argv[argc-1],mode,verify);
            const auto model=hd.alpha?"RGBA":"RGB";
            const auto prefix=hd.alpha?"SRA1 · ":"";
            if(!hd.magic){
                printf("原图 · %u × %u · %s 8 位 · %zu B\n",hd.w,hd.h,model,hd.bytes);
            }else if(inspect){
                printf("%s%s · %u × %u · %s 8 位\n%s\n%zu B · 文件校验通过\n",
                       prefix,hd.magic,hd.w,hd.h,model,hd.label,hd.bytes);
            }else{
                printf("%s%s · %u × %u · %zu B · 码流及像素校验通过\n",
                       prefix,hd.label,hd.w,hd.h,hd.bytes);
            }
            return 0;
        }catch(const std::exception& e){fprintf(stderr,"%s\n",e.what());return 1;}
        catch(...){fprintf(stderr,"校验未完成。\n");return 1;}
    }
    char info[1024]={};
    int code=sh_run(argv[argc-2],argv[argc-1],mode,pack?0:1,info,sizeof info);
    fprintf(code?stderr:stdout,"%s\n",info);return code;
}
