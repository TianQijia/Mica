// SHC research container. The range streams are portable C++17;
// the application and these file IO helpers target macOS.
#include <png.h>
#include "../../archive/convert.hpp"
#include "../../image_limits.hpp"
#include "sra.hpp"
#include <zlib.h>
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
#include <fcntl.h>
#include <unistd.h>
#include "weights.inc"
using Byte=uint8_t;
using Buf=std::vector<Byte>;
using namespace std::chrono;
#define API(name) extern "C" int name##_encode(int,int,int,int,const Byte*,Byte**,size_t*); \
    extern "C" int name##_decode(int,const Byte*,size_t,int,int,Byte*); \
    extern "C" void name##_free(Byte*);
API(pyr) API(chr) API(den) API(ctx) API(fast) API(tur) API(fit) API(pri) API(pro) API(fus) API(dic) API(qc) API(arc) API(mgd) API(viv) API(hue) API(spd)
extern "C" double mgd_metric(int);
extern "C" double viv_metric(int);
extern "C" double hue_metric(int);
extern "C" int pyr_init(const Byte*,size_t,int);
extern "C" int ctx_init(const Byte*,size_t);

namespace {
struct Codec{
    const char* magic,*label;
    decltype(&pyr_encode) encode;
    decltype(&pyr_decode) decode;
    decltype(&pyr_free) release;
};
constexpr Codec codecs[]={
    {"PYM1","PYM · Metal",pyr_encode,pyr_decode,pyr_free},
    {"PYM1","PYM · CPU",pyr_encode,pyr_decode,pyr_free},
    {"CHR1","CHR1 · CPU",chr_encode,chr_decode,chr_free},
    {"DEN1","DEN1 · CPU",den_encode,den_decode,den_free},
    {"SHC1","CXM · CPU",ctx_encode,ctx_decode,ctx_free},
    {"PYF1","PYF · Metal + 8 路",fast_encode,fast_decode,fast_free},
    {"PYF1","PYF · CPU 8 路",fast_encode,fast_decode,fast_free},
    {"TUR1","TUR1 · CPU 8 线程",tur_encode,tur_decode,tur_free},
    {"FIT1","FIT1 · 逐图拟合",fit_encode,fit_decode,fit_free},
    {"PRI1","PRI1 · 分区选优",pri_encode,pri_decode,pri_free},
    {"PRO1","PRO1 · 实用强压",pro_encode,pro_decode,pro_free},
    {"FUS1","FUS1 · 动态字典与像素修正",fus_encode,fus_decode,fus_free},
    {"DIC1","DIC1 · 动态字典",dic_encode,dic_decode,dic_free},
    {"QCH1","QCH1 · 均衡回归",qc_encode,qc_decode,qc_free},
    {"QCH1","QCH1 · 精细回归",qc_encode,qc_decode,qc_free},
    {"QCH1","QCH1 · 快速回归",qc_encode,qc_decode,qc_free},
    {"","归档 · 双路选优",arc_encode,arc_decode,arc_free},
    {"MGD1","MGD1 · 逐图拟合",mgd_encode,mgd_decode,mgd_free},
    {"VIV1","VIV1 · 轻量训练",viv_encode,viv_decode,viv_free},
    {"HUE1","HUE1 · 色彩拟合",hue_encode,hue_decode,hue_free},
    {"SPD1","SPD1 · 轻量 CPU",spd_encode,spd_decode,spd_free}
};
constexpr int modeCount=sizeof(codecs)/sizeof(Codec);
int workers(int mode){return mode>=5?8:1;}
std::mutex gate;
using Error=std::runtime_error;
struct Image{
    int w=0,h=0;
    Buf rgb,alpha; // empty alpha means implicit 255
    const char* model() const{return alpha.empty()?"RGB":"RGBA";}
    bool operator==(const Image& other)const{
        return w==other.w && h==other.h && rgb==other.rgb && alpha==other.alpha;
    }
};
void validate(uint32_t w,uint32_t h,size_t bytes){
    if(!shlimit::fits(w,h,bytes))throw Error(shlimit::reason(w,h,bytes));
}
uint32_t read32(const Byte* p){return p[0]|(p[1]<<8)|(p[2]<<16)|(uint32_t(p[3])<<24);}
void append32(Buf& v,uint32_t x){for(int i=0;i<4;i++)v.push_back(Byte(x>>(i*8)));}
uint32_t checksum(const Byte* p,size_t n){return uint32_t(crc32(0,p,unsigned(n)));}
void prepare(int mode) {
    if(mode<0||mode>=modeCount)throw Error("请选择有效的压缩模式。");
    if((mode<2||mode==5||mode==6) && pyr_init(pyramidWeights,sizeof(pyramidWeights),mode==0||mode==5))
        throw Error("Metal 初始化失败，请切换到对应的 CPU 版本 再试。");
    if(mode==4 && ctx_init(contextWeights,sizeof(contextWeights)))
        throw Error("无法初始化条件模型。");
}
Buf read(const char *f){
    std::ifstream in(f,std::ios::binary|std::ios::ate);
    auto s=in.tellg();
    if(s<=0||s>std::streamoff(shp::maxImageSourceBytes)) throw Error("无法读取文件，或文件超过 512 MiB。");
    Buf v(static_cast<size_t>(s));
    if(!in.seekg(0).read(reinterpret_cast<char*>(v.data()),s)) throw Error("源文件不完整。");
    return v;
}
void writeNew(const char* path,const Buf& data){
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0644);
    if(fd<0)throw Error(errno==EEXIST?"同名文件已存在，请另取一个文件名。":"不能写入目标目录。");
    size_t offset=0;
    while(offset<data.size()){
        auto n=::write(fd,data.data()+offset,data.size()-offset);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)break;
        offset+=size_t(n);
    }
    if(close(fd)!=0||offset!=data.size()){
        unlink(path);throw Error("未能写完文件。");
    }
}
Image input(const Buf& b,const char* path){
    shp::RasterData raster;
    std::string why;
    if(!shp::imagePixels(b,path,raster,why))throw Error(why.empty()?"无法解码静态图像。":why);
    // imagePixels has already checked the shared budget before allocating
    // RGBA. Do not debit that same live buffer a second time.
    if(!shlimit::dimensions(raster.w,raster.h))throw Error(shlimit::reason(raster.w,raster.h,b.size()));
    Image im; im.w=int(raster.w);im.h=int(raster.h);
    const size_t pixels=size_t(im.w)*im.h;
    if(raster.rgba.size()!=4*pixels)throw Error("解码尺寸与像素数量不匹配。");
    im.rgb.resize(pixels*3);
    for(size_t i=0;i<pixels;++i){
        const auto* sample=raster.rgba.data()+4*i;
        memcpy(im.rgb.data()+3*i,sample,3);
        if(sample[3]!=255) {
            if(im.alpha.empty())im.alpha.assign(pixels,255);
            im.alpha[i]=sample[3];
        }
    }
    return im;
}
Buf pngBytes(const Image& im){
    Buf rgba;
    if(!im.alpha.empty()){
        rgba.resize(im.alpha.size()*4);
        for(size_t i=0;i<im.alpha.size();++i){
            memcpy(rgba.data()+4*i,im.rgb.data()+3*i,3);
            rgba[4*i+3]=im.alpha[i];
        }
    }
    const Byte* pixels=rgba.empty()?im.rgb.data():rgba.data();
    const png_uint_32 format=im.alpha.empty()?PNG_FORMAT_RGB:PNG_FORMAT_RGBA;
    for(png_uint_32 flags : {png_uint_32(PNG_IMAGE_FLAG_FAST), png_uint_32(0)}){
        png_image png{};png.version=PNG_IMAGE_VERSION;png.width=im.w;png.height=im.h;
        png.format=format;png.flags=flags;
        size_t n=std::min<size_t>(PNG_IMAGE_PNG_SIZE_MAX(png),shp::maxImageSourceBytes);
        Buf result(n);
        if(png_image_write_to_memory(&png,result.data(),&n,0,pixels,0,nullptr)){
            result.resize(n);
            return result;
        }
        if(flags==PNG_IMAGE_FLAG_FAST && n>shp::maxImageSourceBytes)continue;
        throw Error(n>shp::maxImageSourceBytes?"还原的 PNG 超过 512 MiB。":"无法生成 PNG。");
    }
    throw Error("无法生成 PNG。");
}
bool verifyPngPixels(const Buf& data,const Image& expected){
    png_image png{};png.version=PNG_IMAGE_VERSION;
    if(!png_image_begin_read_from_memory(&png,data.data(),data.size()))return false;
    if(png.width!=unsigned(expected.w)||png.height!=unsigned(expected.h)){
        png_image_free(&png);return false;
    }
    const bool hasAlpha=!expected.alpha.empty();
    png.format=hasAlpha?PNG_FORMAT_RGBA:PNG_FORMAT_RGB;
    const size_t pixels=size_t(expected.w)*expected.h;
    Buf decoded(pixels*(hasAlpha?4:3));
    if(!png_image_finish_read(&png,nullptr,decoded.data(),0,nullptr))return false;
    if(!hasAlpha)return decoded==expected.rgb;
    for(size_t i=0;i<pixels;++i){
        if(memcmp(decoded.data()+4*i,expected.rgb.data()+3*i,3)!=0||decoded[4*i+3]!=expected.alpha[i])
            return false;
    }
    return true;
}
Buf addAlpha(Buf inner,const Image& im){
    if(im.alpha.empty())return inner;
    if(inner.size()>shp::maxImageSourceBytes || shalpha::matches(inner.data(),inner.size()))
        throw Error("不支持嵌套透明档案。");
    Buf out{'S','R','A','1'};
    append32(out,uint32_t(inner.size()));append32(out,im.w);append32(out,im.h);
    out.insert(out.end(),inner.begin(),inner.end());
    const size_t start=out.size();
    uLongf n=compressBound(im.alpha.size());
    out.resize(start+n);
    if(compress2(out.data()+start,&n,im.alpha.data(),im.alpha.size(),6)!=Z_OK)
        throw Error("透明通道压缩失败。");
    out.resize(start+n);
    append32(out,checksum(im.alpha.data(),im.alpha.size()));
    append32(out,checksum(out.data(),out.size()));
    if(out.size()>shp::maxImageSourceBytes)throw Error("图像档案超过 512 MiB。");
    return out;
}
int identify(const Buf& b,int pref){
    if(b.size()<4)return -1;
    const Byte* p=b.data();size_t n=b.size();
    bool alpha=shalpha::matches(p,n);
    if(alpha){
        uint32_t w,h;
        if(shalpha::unwrap(b.data(),b.size(),p,n,w,h))throw Error("透明档案头或校验异常。");
    }
    for(int i=0;i<modeCount;++i)if(codecs[i].magic[0]&&!memcmp(p,codecs[i].magic,4)){
        if(i==13 && n>=8 && read32(p+4)<=2) return 13+int(read32(p+4));
        const bool metal=(pref==0||pref==5);
        return !metal&&(i==0||i==5)?i+1:i;
    }
    if(alpha)throw Error("无法识别透明档案中的 RGB 码流。");
    return -1;
}
Image decode(const Buf& b,int mode){
    const Byte* data=b.data();
    size_t n=b.size();
    const bool hasAlpha=shalpha::matches(data,n);
    uint32_t w=0,h=0;
    if(hasAlpha && shalpha::unwrap(b.data(),b.size(),data,n,w,h))
        throw Error("透明档案头或校验异常。");
    if(n<29||mode<0||mode>=modeCount||read32(data+n-4)!=checksum(data,n-4))
        throw Error("档案校验失败，数据可能损坏。");
    w=read32(data+8);h=read32(data+12);
    validate(w,h,b.size());
    Image im;im.w=int(w);im.h=int(h);
    im.rgb.resize(size_t(im.w)*im.h*3);
    if(codecs[mode].decode(workers(mode),data,n-8,im.w,im.h,im.rgb.data())!=0||
       checksum(im.rgb.data(),im.rgb.size())!=read32(data+n-8))
        throw Error("解码结果与原始像素不一致，或模型版本不匹配。");
    if(hasAlpha){
        im.alpha.resize(size_t(w)*h);
        if(shalpha::decode(b.data(),b.size(),im.alpha.data(),im.alpha.size()))
            throw Error("透明通道校验失败。");
        // Normalize an all-opaque third-party wrapper just like PNG input.
        if(std::all_of(im.alpha.begin(),im.alpha.end(),[](Byte a){return a==255;}))im.alpha.clear();
    }
    return im;
}
double elapsed(steady_clock::time_point t){return duration<double,std::milli>(steady_clock::now()-t).count();}
}
extern "C" int sh_preview(const char* src,int mode,void (*accept)(int,int,const Byte*,const Byte*,void*),
                           void* context,char* msg,size_t cap){
    try{
        if(!src||!accept||!msg||!cap)throw Error("预览参数无效。");
        const auto b=read(src);const int found=identify(b,mode);
        // Only the older neural backends mutate shared model/device state.
        // Independent thumbnails must not hold a lock that stalls the viewer.
        std::unique_lock<std::mutex> lock(gate,std::defer_lock);
        if(found==0 || found==1 || found==4 || found==5 || found==6)lock.lock();
        if(found>=0)prepare(found);
        auto t=steady_clock::now();
        auto image=found>=0?decode(b,found):input(b,src);
        double ms=elapsed(t);
        accept(image.w,image.h,image.rgb.data(),image.alpha.empty()?nullptr:image.alpha.data(),context);
        snprintf(msg,cap,"%s%s · %d × %d · %s 8 位\n%s · %.1f ms\n%.3f MiB%s",
                 shalpha::matches(b.data(),b.size())?"SRA1 · ":"",found>=0?codecs[found].magic:"原图",image.w,image.h,image.model(),
                 found>=0?codecs[found].label:"读取原图",ms,b.size()/1048576.,
                 found>=0?" · 像素校验通过":"");
        return 0;
    }catch(const std::exception& e){if(msg&&cap)snprintf(msg,cap,"%s",e.what());return 1;}
    catch(...){if(msg&&cap)snprintf(msg,cap,"预览未完成。");return 2;}
}
extern "C" int sh_run(const char* src,const char* dest,int mode,int action,char* msg,size_t cap){
    std::lock_guard<std::mutex> lock(gate);
    try {
        if(!src||!dest||!msg||!cap||action<0||action>1)throw Error("参数无效。");
        auto b=read(src);
        const size_t sourceSize=b.size();
        const int found=identify(b,mode);
        if(action==0){
            if(found>=0)throw Error("这是 SHC 档案，请选择解压。");
            auto im=input(b,src);
            Buf().swap(b);
            prepare(mode);
            auto t=steady_clock::now();
            Byte* p=nullptr;size_t n=0;
            const auto& c=codecs[mode];
            if(c.encode(mode>=13&&mode<=15?mode-13:0,workers(mode),im.w,im.h,im.rgb.data(),&p,&n)!=0||!p)throw Error(mode>=17&&mode<=19?"逐图训练或编码失败，请检查 Metal 可用性，或改用 FUS1。":"压缩未完成。");
            std::unique_ptr<Byte,decltype(c.release)> owner(p,c.release);
            if(n>shp::maxImageSourceBytes-8)throw Error("图像档案超过 512 MiB。");
            Buf result;result.reserve(n+8);
            result.insert(result.end(),p,p+n);
            owner.reset();
            append32(result,checksum(im.rgb.data(),im.rgb.size()));
            append32(result,checksum(result.data(),result.size()));
            result=addAlpha(std::move(result),im);
            const auto enc=elapsed(t);t=steady_clock::now();
            auto test=decode(result,mode);
            if(!(im==test))throw Error("像素未通过验证，已停止保存。");
            const auto dec=elapsed(t);writeNew(dest,result);
            snprintf(msg,cap,"%s%s · %d × %d\n%.3f MiB · %s 压缩倍率 %.2f×\n相对输入文件 %+.2f%%\n编码 %.0f ms · 复核 %.0f ms\n全部像素一致",im.alpha.empty()?"":"SRA1 · ",c.label,im.w,im.h,result.size()/1048576.,im.model(),double(im.rgb.size()+im.alpha.size())/result.size(),100.*result.size()/sourceSize-100,enc,dec);
            if(mode>=17 && mode<=19 && cap>std::strlen(msg)+1){
                auto metric=mode==17?mgd_metric:mode==18?viv_metric:hue_metric;
                const size_t used=std::strlen(msg);
                if(metric(2)>0)
                    snprintf(msg+used,cap-used,"\n训练 %.1f ms（含 GPU %.1f ms）\n3 KiB 权重 · CPU 整数解码",metric(1),metric(0));
                else snprintf(msg+used,cap-used,"\n小图走整数预测，未训练模型。");
            }
        }else{
            if(action==1&&found<0)throw Error("此文件并非可解码的 SHC 档案。");
            if(found>=0)prepare(found);
            auto t=steady_clock::now();
            auto im=decode(b,found);
            double ms=elapsed(t);
            Buf().swap(b);
            const auto png=pngBytes(im);
            if(!verifyPngPixels(png,im))throw Error("PNG 回读校验失败。");
            writeNew(dest,png);
            snprintf(msg,cap,"%d × %d · %s 8 位\n%s · %.0f ms\n%.3f MiB · 像素校验通过",im.w,im.h,im.model(),codecs[found].label,ms,sourceSize/1048576.);
        }
        return 0;
    }catch(const std::exception& e){if(msg&&cap)snprintf(msg,cap,"%s",e.what());return 1;}
    catch(...){if(msg&&cap)snprintf(msg,cap,"未能完成操作。");return 2;}
}
extern "C" int sh_cli(int argc,const char** argv){
    const char* modes[]={"metal","cpu","chroma","dense","context","fastmetal","fastcpu","turbo","fitted","prism","pro","fusion","dict","quick","quality","light","archive","metalfit","vivid","hue","speed"};
    static_assert(sizeof(modes)/sizeof(modes[0])==modeCount);
    const char* help=R"(Mica Studio 1.4
  shc pack   [模式] 图片 输出.shc
  shc unpack [cpu|metal] 输入.shc 输出.png
  shc verify [cpu|metal] 输入.shc
  shc info   [cpu|metal] 图片或档案
  shc --version
  shc --formats
  shc --limits

默认压缩用 fusion，解码自动识别格式，神经网络默认用 cpu。
  fusion            FUS1  动态字典，自动检测适合逐像素无损修正的图像
  vivid             VIV1  Metal 轻量逐图训练，CPU 整数解码
  hue               HUE1  Metal 加权色彩拟合，CPU 整数解码
  speed             SPD1  纯 CPU 轻量拟合
  metalfit          MGD1  Metal 逐图训练，CPU 整数解码与动态字典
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
  fastmetal / fastcpu     PYF1  8 路并行网络
  metal / cpu             PYM1  基础网络

输入为单帧 RGB8 或 RGBA8，具体扩展名见 shc --formats。
按可用内存和文件大小动态评估，可支持 16K。单边最多 32768，总计最多 268435456 像素。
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
    if(argc==2&&!strcmp(argv[1],"--version")){puts("Mica Studio 1.4 (SHC)");return 0;}
    if(argc==1||(argc==2&&(!strcmp(argv[1],"--help")||!strcmp(argv[1],"-h")))){fputs(help,stdout);return 0;}
    bool pack=!strcmp(argv[1],"pack"), unpack=!strcmp(argv[1],"unpack"), verify=!strcmp(argv[1],"verify"), inspect=!strcmp(argv[1],"info");
    int minArgs=verify||inspect?3:4;
    if(!(pack||unpack||verify||inspect)||argc<minArgs||argc>minArgs+1){fputs(help,stderr);return 2;}
    int mode=pack?11:1;
    if(argc==minArgs+1) {
        mode=0;
        while(mode<modeCount&&strcmp(argv[2],modes[mode]))++mode;
        if(mode==modeCount||(!pack&&mode>1)){fprintf(stderr,"无效模式。请运行 shc --help 查看用法。\n");return 2;}
    }
    if(inspect){
        char msg[1024]={};
        try{
            const auto b=read(argv[argc-1]);
            const int found=identify(b,mode);
            if(found>=0){
                const Byte* data=b.data();size_t n=b.size();
                const bool hasAlpha=shalpha::matches(data,n);
                uint32_t w=0,h=0;
                if(hasAlpha && shalpha::unwrap(b.data(),b.size(),data,n,w,h))
                    throw Error("透明档案头或校验异常。");
                if(n<29||read32(data+n-4)!=checksum(data,n-4))
                    throw Error("档案校验失败，数据可能损坏。");
                w=read32(data+8);h=read32(data+12);
                if(!shlimit::dimensions(w,h))throw Error(shlimit::reason(w,h,b.size()));
                snprintf(msg,sizeof msg,"%s%s · %u × %u · %s 8 位\n%s\n%.3f MiB · 档案头校验通过",
                         hasAlpha?"SRA1 · ":"",codecs[found].magic,w,h,hasAlpha?"RGBA":"RGB",
                         codecs[found].label,b.size()/1048576.);
                fprintf(stdout,"%s\n",msg);
                return 0;
            }
        }catch(const std::exception& e){fprintf(stderr,"%s\n",e.what());return 1;}
        catch(...){fprintf(stderr,"预览未完成。\n");return 2;}
        int rc=sh_preview(argv[argc-1],mode,[](int,int,const Byte*,const Byte*,void*){},nullptr,msg,sizeof msg);
        fprintf(rc?stderr:stdout,"%s\n",msg);return rc;
    }
    if(verify){
        try{
            auto b=read(argv[argc-1]);
            const int found=identify(b,mode);
            if(found<0)throw Error("无法识别 SHC 档案。");
            prepare(found);
            auto image=decode(b,found);
            printf("%s%s · %d × %d · %zu B · 码流及像素校验通过\n",shalpha::matches(b.data(),b.size())?"SRA1 · ":"",codecs[found].label,image.w,image.h,b.size());
            return 0;
        }catch(const std::exception& e){fprintf(stderr,"%s\n",e.what());return 1;}
        catch(...){fprintf(stderr,"校验未完成。\n");return 1;}
    }
    char info[1024]={};
    int code=sh_run(argv[argc-2],argv[argc-1],mode,pack?0:1,info,sizeof info);
    fprintf(code?stderr:stdout,"%s\n",info);return code;
}
