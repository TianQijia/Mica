#include "image_records.hpp"
#include "work_queue.hpp"
#include "../formats/jpeg_exact.hpp"
#include "../../image/services/pixel_codec.hpp"
#include <algorithm>
#include <memory>
#include <mutex>
#include <zstd.h>

namespace shp {
thread_local unsigned codecThreadCap=8;
namespace {
int codecWorkers(int mode){
    const int workers=shpixel::workers(mode);
    return shpixel::neural(mode)?workers:std::min(int(codecThreadCap),workers);
}
struct PixelReader { Kind kind; PixelMode mode; };
constexpr PixelReader readers[]={
    {Image,shmode::Fusion},{Trained,shmode::Mgd},{Speed,shmode::Speed},
    {Jxl,shmode::Jxl3},{Webp,shmode::Webp},{TurboImage,shmode::Turbo},
    {VividImage,shmode::Vivid},{HueImage,shmode::Hue},{Dictionary,shmode::Dict},
    {QuickImage,shmode::Quick},{ChromaImage,shmode::Chroma},{DenseImage,shmode::Dense},
    {ContextImage,shmode::Context},{FittedImage,shmode::Fitted},{PrismImage,shmode::Prism},
    {ProImage,shmode::Pro},{PyramidImage,shmode::PyramidCPU},{ParallelImage,shmode::FastCPU}
};
PixelMode decoderMode(Kind kind){
    for(const auto& r:readers)if(r.kind==kind)return r.mode;
    fail("未知的图片编码");
}
// PYM1/PYF1 and CXM share mutable network state. Keep initialization and
// use together even when probing native SHCs on the read-ahead threads.
std::mutex modelGate;
std::unique_lock<std::mutex> prepareModel(PixelMode mode){
    std::unique_lock<std::mutex> lock(modelGate,std::defer_lock);
    if(shpixel::neural(mode)){lock.lock();shpixel::prepare(mode);}
    return lock;
}
}
const char* tagFor(Kind kind){return shpixel::codecs[decoderMode(kind)].magic;}
bool knownTag(std::string_view tag){
    return std::any_of(std::begin(readers),std::end(readers),[&](const PixelReader& r){
        return tag==shpixel::codecs[r.mode].magic;
    });
}
Kind rootKind(const Bytes& b){
    if(b.size()>=4)for(const auto& r:readers)
        if(!memcmp(b.data(),shpixel::codecs[r.mode].magic,4))return r.kind;
    return Plain;
}
bool readImage(const Bytes& b,Picture& p,u32 expectedW,u32 expectedH){
    const auto kind=rootKind(b);
    const size_t n=b.size();
    if(n<29||kind==Plain||le(&b[n-4])!=crc(b.data(),n-4))return false;
    u32 w=le(&b[8]),h=le(&b[12]);if(!validPixels(w,h))return false;
    if(expectedW&&(w!=expectedW||h!=expectedH))return false;
    const auto mode=decoderMode(kind);
    auto lock=prepareModel(mode);
    p={w,h,Bytes(size_t(3)*w*h)};
    const auto decode=shpixel::codecs[mode].decode;
    return !decode(codecWorkers(mode),b.data(),n-8,w,h,p.rgb.data())&&le(&b[n-8])==crc(p.rgb.data(),p.rgb.size());
}
Bytes encode(const Picture& p,PixelMode mode){
    require(mode!=shmode::Auto,"未指定图片编码");
    auto lock=prepareModel(mode);
    uint8_t* raw=nullptr;size_t n=0;
    const auto& codec=shpixel::codecs[mode];
    int rc=codec.encode(shpixel::preset(mode),codecWorkers(mode),p.w,p.h,p.rgb.data(),&raw,&n);
    std::unique_ptr<uint8_t,decltype(&fus_free)> guard(raw,codec.release);
    if(rc||!raw||!n||n>imageCap-8)return {};
    Bytes b;b.reserve(n+8);b.insert(b.end(),raw,raw+n);
    put(b,crc(p.rgb.data(),p.rgb.size()));put(b,crc(b.data(),b.size()));return b;
}

void framePart(Bytes& data,const Bytes& part,size_t limit){
    require(part.size()<=limit,"SHC 图片数据过大");
    put(data,u32(part.size()));append(data,part);
}
// Archive-local SHC frames: JPG1 codes the original quantized coefficients.
// IMG1 carries a verified pixel SHC, optional alpha and a reconstruction stream
// for source encoders that cannot be replayed by a short parameter recipe.
Bytes shcFrame(const char* magic,u32 w,u32 h,const Bytes& source){
    Bytes bytes(magic,magic+4);put(bytes,source.size());put(bytes,w);put(bytes,h);return bytes;
}
void sealFrame(Bytes& b,const Bytes& src){
    put(b,crc(src.data(),src.size()));put(b,crc(b.data(),b.size()));
}
static void checkFrame(const Bytes& b,const Entry& e,const char* magic){
    require(b.size()>=24&&!std::memcmp(b.data(),magic,4)&&le(&b[4])==e.size&&le(&b[8])==e.w&&
            le(&b[12])==e.h&&le(&b[b.size()-4])==crc(b.data(),b.size()-4),"SHC 容器校验失败");
}
Bytes readJpg(const Bytes& b,const Entry& e){
    checkFrame(b,e,"JPG1");
    auto out=unpackJpeg(Bytes(b.begin()+16,b.end()-8),e.size);
    u32 w,h;
    require(crc(out.data(),out.size())==le(&b[b.size()-8])&&jpegDimensions(out,w,h)&&w==e.w&&h==e.h,
            "JPEG 复原校验失败");
    return out;
}
Bytes readExtended(const Bytes& b,const Entry& e){
    checkFrame(b,e,"IMG1");
    Reader r{b,16};
    auto encoded=r.bytes(imageCap);Picture p;
    require(readImage(encoded,p,e.w,e.h),"SHC 像素校验失败");
    Bytes().swap(encoded);
    auto alpha=r.bytes(alphaCap);
    if(!alpha.empty())append(p.rgb,inflateBlock(alpha,size_t(e.w)*e.h));
    Bytes().swap(alpha);
    require(r.word()==crc(p.rgb.data(),p.rgb.size()),"颜色与透明度校验失败");
    require(r.pos+8<b.size());
    auto n=b.size()-r.pos-8;
    const auto *frame=b.data()+r.pos;
    require(ZSTD_getFrameContentSize(frame,n)==e.size,"图片修正数据长度错误");
    Bytes out(e.size);
    std::unique_ptr<ZSTD_DCtx,decltype(&ZSTD_freeDCtx)> ctx(ZSTD_createDCtx(),ZSTD_freeDCtx);
    require(bool(ctx),"无法创建还原缓冲区");
    size_t got=ZSTD_decompress_usingDict(ctx.get(),out.data(),out.size(),frame,n,p.rgb.data(),p.rgb.size());
    require(!ZSTD_isError(got)&&got==out.size()&&crc(out.data(),out.size())==le(&b[b.size()-8]),"图片修正校验失败");
    return out;
}
}
