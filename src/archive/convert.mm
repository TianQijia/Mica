#include "convert.hpp"
#include "../image_limits.hpp"
#include "../image/native/jxl.hpp"
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <CoreGraphics/CoreGraphics.h>
#include <png.h>
#include <webp/decode.h>
#include <zlib.h>
#include <stdexcept>
#include <turbojpeg.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

namespace shp {
namespace {
using B=uint8_t;
constexpr size_t maxBytes=maxImageSourceBytes;
constexpr const char* damaged="图片数据不完整或格式异常";
constexpr const char* multi="多帧、动画或含附加影像";
constexpr const char* depth="高位深或浮点图像";
void require(bool ok,const char* why=damaged) { if(!ok) throw why; }
void dimensions(uint32_t w,uint32_t h,size_t bytes) {
    if(!shlimit::fits(w,h,bytes))throw std::runtime_error(shlimit::reason(w,h,bytes));
}
uint32_t be(const B* p) {
    return uint32_t(p[0])<<24 | uint32_t(p[1])<<16 | uint32_t(p[2])<<8 | p[3];
}
uint32_t le(const B* p) {
    return uint32_t(p[3])<<24 | uint32_t(p[2])<<16 | uint32_t(p[1])<<8 | p[0];
}
bool tag(const B* p,const char* key) { return std::memcmp(p,key,4)==0; }
std::string extension(const std::string& name) {
    const auto dot=name.rfind('.');
    if(dot==std::string::npos || name.size()-dot>5) return {};
    std::string ext=name.substr(dot+1);
    for(char& c:ext) if(c>='A' && c<='Z') c=char(c-'A'+'a');
    return ext;
}

struct Raster : RasterData {
    size_t fileBytes=0;
    void allocate(unsigned x,unsigned y) {
        dimensions(x,y,fileBytes);
        w=x; h=y;
        rgba.resize(size_t(x)*y*4);
    }
};

struct PngCursor {const B* p; size_t n;};
void pngRead(png_structp s,png_bytep dst,png_size_t len) {
    auto& input=*static_cast<PngCursor*>(png_get_io_ptr(s));
    if(len>input.n) png_error(s,"truncated PNG");
    std::memcpy(dst,input.p,len);
    input.n-=len; input.p+=len;
}
void pngFail(png_structp s,const char*) { png_longjmp(s,1); }
void pngWarn(png_structp,const char*) {}
void readPng(const Bytes& f,Raster& im) {
    require(f.size()>=33 && be(f.data()+8)==13 && tag(f.data()+12,"IHDR"));
    require(f[24]<=8,depth);
    for(size_t i=8;i<f.size();) {
        require(12<=f.size()-i);
        const size_t n=be(f.data()+i);
        const B* key=f.data()+i+4;
        require(n<=f.size()-i-12);
        require(!tag(key,"acTL") && !tag(key,"fcTL") && !tag(key,"fdAT"),multi);
        i+=n+12;
        if(tag(key,"IEND")) require(i==f.size());
    }
    im.allocate(be(f.data()+16),be(f.data()+20));
    std::vector<png_bytep> rows(im.h);
    for(unsigned y=0;y<im.h;++y) rows[y]=im.rgba.data()+size_t(y)*im.w*4;
    PngCursor input{f.data(),f.size()};
    auto png=png_create_read_struct(PNG_LIBPNG_VER_STRING,nullptr,pngFail,pngWarn);
    require(png);
    auto info=png_create_info_struct(png);
    if(!info) { png_destroy_read_struct(&png,nullptr,nullptr); throw damaged; }
    if(setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png,&info,nullptr);
        throw damaged;
    }
    png_set_read_fn(png,&input,pngRead);
    png_set_crc_action(png,PNG_CRC_ERROR_QUIT,PNG_CRC_ERROR_QUIT);
    png_read_info(png,info);
    int fmt=png_get_color_type(png,info);
    // No gamma transform or premultiplication. Preserve fully transparent RGB.
    png_set_expand(png);
    if(fmt==PNG_COLOR_TYPE_GRAY || fmt==PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    if(!(fmt&PNG_COLOR_MASK_ALPHA) && !png_get_valid(png,info,PNG_INFO_tRNS))
        png_set_add_alpha(png,255,PNG_FILLER_AFTER);
    png_set_interlace_handling(png);
    png_read_update_info(png,info);
    if(png_get_rowbytes(png,info)!=size_t(im.w)*4) png_error(png,"layout");
    png_read_image(png,rows.data());
    png_read_end(png,nullptr);
    png_destroy_read_struct(&png,&info,nullptr);
}

void readWebp(const Bytes& f,Raster& im) {
    require(f.size()>=20 && le(f.data()+4)==f.size()-8);
    WebPBitstreamFeatures info{};
    require(WebPGetFeatures(f.data(),f.size(),&info)==VP8_STATUS_OK);
    require(!info.has_animation,multi);
    int frames=0;
    for(size_t i=12;i<f.size();) {
        require(f.size()-i>=8);
        const B* q=f.data()+i;
        const size_t n=le(q+4);
        require(n+(n&1)<=f.size()-i-8);
        require(!tag(q,"ANIM") && !tag(q,"ANMF"),multi);
        if(tag(q,"VP8 ") || tag(q,"VP8L")) ++frames;
        i+=8+n+(n&1);
    }
    require(frames==1,multi);
    im.allocate(info.width,info.height);
    require(WebPDecodeRGBAInto(f.data(),f.size(),im.rgba.data(),im.rgba.size(),int(im.w*4)));
}
void readJpeg(const Bytes& f,Raster& im) {
    // Reject multi-picture / gain-map JPEG and appended images. A stuffed FF00
    // in entropy data is not a marker. APP1 stays in the original container.
    size_t i=2;
    bool end=false;
    while(i<f.size()) {
        while(i<f.size() && f[i]!=255) ++i;
        while(i<f.size() && f[i]==255) ++i;
        require(i<f.size());
        const B marker=f[i++];
        if(marker==0xd9) {end=true;break;}
        require(marker!=0xd8,multi);
        if(marker==0 || marker==1 || (marker>=0xd0 && marker<=0xd7)) continue;
        require(f.size()-i>=2);
        const size_t n=(f[i]<<8)+f[i+1];
        require(n>=2 && n<=f.size()-i);
        const B* q=f.data()+i+2;
        if(marker==0xe2 && n>=6) require(!tag(q,"MPF\0"),multi);
        i+=n;
    }
    require(end);
    require(std::all_of(f.begin()+i,f.end(),[](B v){return v==0 || v==255;}),multi);
    std::unique_ptr<void,decltype(&tj3Destroy)> jpeg(tj3Init(TJINIT_DECOMPRESS),tj3Destroy);
    require(jpeg && !tj3Set(jpeg.get(),TJPARAM_STOPONWARNING,1) &&
            !tj3DecompressHeader(jpeg.get(),f.data(),f.size()));
    require(tj3Get(jpeg.get(),TJPARAM_PRECISION)==8,depth);
    int color=tj3Get(jpeg.get(),TJPARAM_COLORSPACE);
    require(color==TJCS_GRAY || color==TJCS_RGB || color==TJCS_YCbCr,"不支持的 JPEG 色彩空间");
    im.allocate(tj3Get(jpeg.get(),TJPARAM_JPEGWIDTH),tj3Get(jpeg.get(),TJPARAM_JPEGHEIGHT));
    // TurboJPEG's accurate integer DCT, matching the illustration decoder.
    require(!tj3Set(jpeg.get(),TJPARAM_FASTDCT,0) &&
            !tj3Decompress8(jpeg.get(),f.data(),f.size(),im.rgba.data(),0,TJPF_RGBA));
}

template<typename Ref> struct Owner {
    Ref p;
    explicit Owner(Ref q):p(q){require(p);}
    Owner(const Owner&)=delete;
    ~Owner(){CFRelease(p);}
};

// Check HEIF/AVIF container properties before ImageIO can reduce precision.
// Parse only box lengths and the format-specific fields we need.
void inspectBoxes(const B* p,size_t size,unsigned level=0) {
    while(size) {
        require(size>=8);
        const auto* key=p+4;
        uint64_t bytes=be(p);
        unsigned header=8;
        if(bytes==0) bytes=size;
        else if(bytes==1) {
            require(size>=16);
            bytes=(uint64_t(be(p+8))<<32)|be(p+12);
            header=16;
        }
        require(bytes>=header && bytes<=size);
        const auto* q=p+header;
        size_t n=size_t(bytes-header);
        if(level==0) {
            require(!tag(key,"moov"),multi);
            if(tag(key,"ftyp")) {
                for(size_t k=0;k+4<=n;k+=4) if(k!=4)
                    require(!tag(q+k,"avis") && !tag(q+k,"msf1"),multi);
            }
            if(tag(key,"meta")) { require(n>=4); inspectBoxes(q+4,n-4,1); }
        } else if((level==1 && tag(key,"iprp")) || (level==2 && tag(key,"ipco"))) {
            inspectBoxes(q,n,level+1);
        } else if(level==3) {
            if(tag(key,"pixi")) {
                require(n>=5 && n>=5u+q[4]);
                for(unsigned i=0;i<q[4];i++) require(q[5+i]<=8,depth);
            }
            if(tag(key,"av1C")) require(n>=3 && !(q[2]&0x60),depth);
            if(tag(key,"hvcC")) require(n>=19 && !(q[17]&7) && !(q[18]&7),depth);
        }
        p+=bytes;
        size-=size_t(bytes);
    }
}

// ImageIO substitutes black for transparent GIF pixels. If the one image
// exactly fills the logical screen, recover the omitted RGB from its palette.
void restoreGifColor(const Bytes& f,Raster& im) {
    require(f.size()>=13);
    const B* palette=nullptr;
    size_t colors=0,pos=13;
    auto readTable=[&](unsigned flags){
        if(!(flags&128)) return;
        colors=size_t(2)<<(flags&7);
        require(f.size()-pos>=3*colors);
        palette=f.data()+pos;
        pos+=3*colors;
    };
    readTable(f[10]);
    unsigned index=256;
    while(pos<f.size() && f[pos]==0x21) {
        require(f.size()-pos>=3);
        const auto kind=f[pos+1];
        pos+=2;
        if(kind==0xf9) {
            require(f.size()-pos>=6 && f[pos]==4);
            index=f[pos+1]&1 ? f[pos+4] : 256;
        }
        while(pos<f.size() && f[pos]) {
            size_t n=f[pos++];
            require(n<=f.size()-pos);
            pos+=n;
        }
        require(pos<f.size());
        ++pos;
    }
    require(f.size()-pos>=10 && f[pos]==0x2c);
    const B* desc=f.data()+pos;
    require(le(desc+1)==0 && le(desc+5)==(im.w | (im.h<<16)),"GIF 局部帧需保留原件");
    pos+=10;
    readTable(desc[9]);
    require(palette && index<colors);
    for(size_t i=0;i<im.rgba.size();i+=4)
        if(!im.rgba[i+3]) std::memcpy(im.rgba.data()+i,palette+index*3,3);
}

void readSystem(const Bytes& f,const std::string& ext,Raster& im) {
    const auto* src=f.data();
    if(ext=="heic" || ext=="heif" || ext=="avif") {
        require(tag(src+4,"ftyp"));
        inspectBoxes(src,f.size());
    } else if(ext=="gif") require(tag(src,"GIF8"));
    else if(ext=="bmp") require(src[0]=='B' && src[1]=='M');
    else if(ext=="tif" || ext=="tiff") require(tag(src,"II*\0") || tag(src,"MM\0*"));
    else throw damaged;

    Owner<CFDataRef> data(CFDataCreateWithBytesNoCopy(nullptr,src,CFIndex(f.size()),kCFAllocatorNull));
    Owner<CGImageSourceRef> source(CGImageSourceCreateWithData(data.p,nullptr));
    require(CGImageSourceGetStatus(source.p)==kCGImageStatusComplete);
    require(CGImageSourceGetCount(source.p)==1,multi);
    Owner<CFDictionaryRef> map(CGImageSourceCopyPropertiesAtIndex(source.p,0,nullptr));
    auto props=(__bridge NSDictionary*)map.p;
    auto value=[&](CFStringRef key){return props[(__bridge NSString*)key];};
    unsigned bits=[value(kCGImagePropertyDepth) unsignedIntValue];
    require(bits && bits<=8 && ![value(kCGImagePropertyIsFloat) boolValue],depth);
    unsigned width=[value(kCGImagePropertyPixelWidth) unsignedIntValue];
    unsigned height=[value(kCGImagePropertyPixelHeight) unsignedIntValue];
    dimensions(width,height,f.size());
    for(CFStringRef type : {kCGImageAuxiliaryDataTypeDepth,kCGImageAuxiliaryDataTypeDisparity,
                            kCGImageAuxiliaryDataTypeHDRGainMap,kCGImageAuxiliaryDataTypeISOGainMap,
                            kCGImageAuxiliaryDataTypePortraitEffectsMatte}) {
        if(auto aux=CGImageSourceCopyAuxiliaryDataInfoAtIndex(source.p,0,type)) {
            CFRelease(aux);
            throw multi;
        }
    }
    NSDictionary* options=@{(__bridge NSString*)kCGImageSourceShouldAllowFloat:@YES,
                            (__bridge NSString*)kCGImageSourceShouldCacheImmediately:@YES};
    Owner<CGImageRef> image(CGImageSourceCreateImageAtIndex(source.p,0,(__bridge CFDictionaryRef)options));
    require(CGImageSourceGetStatusAtIndex(source.p,0)==kCGImageStatusComplete);
    require(CGImageGetBitsPerComponent(image.p)<=8 && !(CGImageGetBitmapInfo(image.p)&kCGBitmapFloatComponents),depth);
    require(CGImageGetWidth(image.p)==width && CGImageGetHeight(image.p)==height);
    im.allocate(width,height);
    const auto order=CGImageGetBitmapInfo(image.p)&kCGBitmapByteOrderMask;
    if(CGImageGetBitsPerPixel(image.p)==32 && CGImageGetAlphaInfo(image.p)==kCGImageAlphaLast &&
       (order==kCGBitmapByteOrderDefault || order==kCGBitmapByteOrder32Big) &&
       CGColorSpaceGetModel(CGImageGetColorSpace(image.p))==kCGColorSpaceModelRGB) {
        // Straight RGBA from the source, before compositing or color conversion.
        Owner<CFDataRef> raw(CGDataProviderCopyData(CGImageGetDataProvider(image.p)));
        const size_t stride=CGImageGetBytesPerRow(image.p);
        const B* samples=CFDataGetBytePtr(raw.p);
        require(samples && stride>=width*4 && stride<=size_t(CFDataGetLength(raw.p))/height);
        for(unsigned y=0;y<height;++y)
            std::memcpy(im.rgba.data()+size_t(y)*width*4,samples+y*stride,width*4);
        if(ext=="gif") for(size_t i=3;i<im.rgba.size();i+=4)
            if(im.rgba[i]==0) {restoreGifColor(f,im);break;}
        return;
    }
    Owner<CGColorSpaceRef> space(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    const uint32_t mode=uint32_t(kCGImageAlphaPremultipliedLast)|uint32_t(kCGBitmapByteOrder32Big);
    Owner<CGContextRef> ctx(CGBitmapContextCreate(im.rgba.data(),width,height,8,width*4,space.p,mode));
    CGContextSetBlendMode(ctx.p,kCGBlendModeCopy);
    CGContextSetInterpolationQuality(ctx.p,kCGInterpolationNone);
    CGContextDrawImage(ctx.p,CGRectMake(0,0,width,height),image.p);
    CGContextFlush(ctx.p);
    // Premultiplied system images cannot prove preservation of transparent RGB.
    for(size_t k=3;k<im.rgba.size();k+=4)
        require(im.rgba[k]==255,"系统图像含透明像素，保留原件");
}

} // namespace

const std::vector<std::string>& imageExtensions() {
    static const std::vector<std::string> names={
        "png","jpg","jpeg","jpe","jfif","webp","jxl","tif","tiff","bmp","gif","heic","heif","avif"
    };
    return names;
}
bool canConvert(const std::string& path) {
    const auto& names=imageExtensions();
    return std::find(names.begin(),names.end(),extension(path))!=names.end();
}

namespace {
struct Bitmap {
    unsigned width=0,height=0,channels=0;
    size_t total=0,header=0,stride=0,pad=0,bottom=0;
    bool topDown=false;
    size_t row(unsigned y) const {return header+stride*(topDown ? y : height-1-y);}
};
bool bitmapHeader(const B* b,size_t available,Bitmap& m) {
    if(available<54 || b[0]!='B' || b[1]!='M') return false;
    m.total=le(b+2);
    m.header=le(b+10);
    const unsigned dib=le(b+14);
    if((dib!=40 && dib!=52 && dib!=56 && dib!=108 && dib!=124) ||
       m.header<14+dib || m.header>available || m.total>maxBytes ||
       m.header>m.total || b[26]!=1 || b[27] || b[29] || le(b+30)!=0 ||
       (b[28]!=24 && b[28]!=32)) return false;
    m.width=le(b+18);
    unsigned signHeight=le(b+22);
    m.topDown=signHeight>=0x80000000u;
    m.height=m.topDown ? 0u-signHeight : signHeight;
    dimensions(m.width,m.height,m.total);
    m.channels=b[28]/8;
    size_t bytes=m.width*m.channels;
    m.stride=(bytes+3)&~size_t(3);
    m.pad=m.stride-bytes;
    m.bottom=m.header+m.height*m.stride;
    return m.bottom<=m.total && m.header+m.total-m.bottom<=4u*1024*1024 &&
           (le(b+34)==0 || le(b+34)==m.height*m.stride);
}
bool bitmapPixels(const Bytes& file,Raster& im) {
    Bitmap m;
    if(!bitmapHeader(file.data(),file.size(),m) || file.size()!=m.total) return false;
    im.allocate(m.width,m.height);
    for(unsigned y=0;y<m.height;++y) {
        const auto* q=file.data()+m.row(y);
        auto* rgba=im.rgba.data()+size_t(y)*im.w*4;
        for(unsigned x=0;x<m.width;++x,q+=m.channels,rgba+=4) {
            rgba[0]=q[2];rgba[1]=q[1];rgba[2]=q[0];
            // BI_RGB has an unused high byte. Preserve nonuniform bytes on
            // the fallback path instead of guessing whether it means alpha.
            if(m.channels==4 && q[3]!=0 && q[3]!=255) return false;
            rgba[3]=255;
        }
    }
    return true;
}
uint32_t checksum(const Bytes& b) {
    return uint32_t(crc32(0,b.data(),uInt(b.size())));
}
} // namespace

bool verifyPng(const Bytes& file,uint32_t w,uint32_t h,const Bytes& rgb,const Bytes& alpha) {
    // The SHC decode already reserved the image working set. Read back one
    // row at a time, without re-budgeting the live image and PNG as new input.
    if(!shlimit::dimensions(w,h) || file.empty() || file.size()>maxBytes ||
       rgb.size()!=size_t(w)*h*3 || (!alpha.empty() && alpha.size()!=size_t(w)*h))return false;
    const int format=alpha.empty()?PNG_COLOR_TYPE_RGB:PNG_COLOR_TYPE_RGBA;
    Bytes row(size_t(w)*(alpha.empty()?3:4));
    PngCursor input{file.data(),file.size()};
    auto png=png_create_read_struct(PNG_LIBPNG_VER_STRING,nullptr,pngFail,pngWarn);
    if(!png)return false;
    auto info=png_create_info_struct(png);
    if(!info){png_destroy_read_struct(&png,nullptr,nullptr);return false;}
    if(setjmp(png_jmpbuf(png))){
        png_destroy_read_struct(&png,&info,nullptr);
        return false;
    }
    png_set_read_fn(png,&input,pngRead);
    png_set_crc_action(png,PNG_CRC_ERROR_QUIT,PNG_CRC_ERROR_QUIT);
    png_read_info(png,info);
    if(png_get_image_width(png,info)!=w || png_get_image_height(png,info)!=h ||
       png_get_bit_depth(png,info)!=8 || png_get_color_type(png,info)!=format ||
       png_get_interlace_type(png,info)!=PNG_INTERLACE_NONE || png_get_rowbytes(png,info)!=row.size())
        png_error(png,"layout");
    for(uint32_t y=0;y<h;++y){
        png_read_row(png,row.data(),nullptr);
        const size_t start=size_t(y)*w;
        if(alpha.empty()){
            if(std::memcmp(row.data(),rgb.data()+3*start,row.size()))png_error(png,"RGB");
        }else for(uint32_t x=0;x<w;++x){
            if(std::memcmp(row.data()+4*x,rgb.data()+3*(start+x),3) || row[4*x+3]!=alpha[start+x])
                png_error(png,"RGBA");
        }
    }
    png_read_end(png,nullptr);
    png_destroy_read_struct(&png,&info,nullptr);
    return input.n==0;
}

bool imagePixels(const Bytes& file,const std::string& path,RasterData& out,std::string& reason) {
    if(&file==&out.rgba) { reason="缓冲区重叠"; return false; }
    out={};
    reason.clear();
    @autoreleasepool {
        @try {
            try {
                require(canConvert(path),"未支持的图片类型");
                require(file.size()>=12 && file.size()<=maxBytes,"图片文件大小异常");
                Raster im;im.fileBytes=file.size();
                if(!png_sig_cmp(file.data(),0,8)) readPng(file,im);
                else if(file[0]==255 && file[1]==216) readJpeg(file,im);
                else if(tag(file.data(),"RIFF") && tag(file.data()+8,"WEBP")) readWebp(file,im);
                else if(shjxl::matches(file.data(),file.size())){
                    if(!shjxl::decode(file.data(),file.size(),im.w,im.h,im.rgba,reason))return false;
                }
                else if(!bitmapPixels(file,im)) readSystem(file,extension(path),im);
                out=std::move(im);
                return true;
            } catch(const char* message) { reason=message; }
              catch(const std::runtime_error& error) { reason=error.what(); }
              catch(...) { reason="图像解码或内存分配失败"; }
        } @catch(NSException*) { reason="系统图像解码失败"; }
    }
    return false;
}

// 8 bytes of fixed fields, then the original prefix, trailer and optional
// nonzero row padding. Pixel bytes are regenerated exclusively from RGB8.
Bytes bmpRestore(const Picture& image,const Bytes& recipe) {
    try {
        require(recipe.size()>=8 && recipe.size()<=5u*1024*1024 &&
                recipe[0]=='B' && recipe[1]==1 && recipe[2]<=1 &&
                (recipe[3]==0 || recipe[3]==255));
        Bitmap m;
        require(bitmapHeader(recipe.data()+8,recipe.size()-8,m));
        require(image.w==m.width && image.h==m.height &&
                image.rgb.size()==size_t(image.w)*image.h*3);
        const size_t extras=8+m.header+(m.total-m.bottom);
        require((m.channels==4 || recipe[3]==0) && (!recipe[2] || m.pad) &&
                recipe.size()==extras+(recipe[2]?m.pad*m.height:0));
        Bytes file(m.total);
        std::memcpy(file.data(),recipe.data()+8,m.header);
        std::memcpy(file.data()+m.bottom,recipe.data()+8+m.header,m.total-m.bottom);
        for(unsigned y=0;y<m.height;++y) {
            auto* q=file.data()+m.row(y);
            auto* rgb=image.rgb.data()+size_t(y)*m.width*3;
            for(unsigned x=0;x<m.width;++x,q+=m.channels,rgb+=3) {
                q[0]=rgb[2];q[1]=rgb[1];q[2]=rgb[0];
                if(m.channels==4) q[3]=recipe[3];
            }
            if(recipe[2]) std::memcpy(q,recipe.data()+extras+y*m.pad,m.pad);
        }
        require(le(recipe.data()+4)==checksum(file));
        return file;
    } catch(...) {throw std::runtime_error("BMP 配方或还原字节校验失败");}
}
bool bmpRecipe(const Bytes& file,Picture& image,Bytes& recipe) {
    if(&file==&image.rgb || &file==&recipe || &image.rgb==&recipe) return false;
    image={};
    recipe.clear();
    try {
        Bitmap m;
        if(!bitmapHeader(file.data(),file.size(),m) || file.size()!=m.total) return false;
        const B spare=m.channels==4 ? file[m.header+3] : 0;
        if(spare!=0 && spare!=255) return false;
        Picture candidate{m.width,m.height,Bytes(size_t(m.width)*m.height*3)};
        Bytes pads;
        pads.reserve(m.pad*m.height);
        for(unsigned y=0;y<m.height;++y) {
            const B* q=file.data()+m.row(y);
            B* rgb=candidate.rgb.data()+size_t(y)*m.width*3;
            for(unsigned x=0;x<m.width;++x,q+=m.channels,rgb+=3) {
                rgb[0]=q[2];rgb[1]=q[1];rgb[2]=q[0];
                if(m.channels==4 && q[3]!=spare) return false;
            }
            if(m.pad) pads.insert(pads.end(),q,q+m.pad);
        }
        bool keep=std::any_of(pads.begin(),pads.end(),[](B v){return v!=0;});
        Bytes r{'B',1,uint8_t(keep),spare};
        uint32_t sum=checksum(file);
        for(int i=0;i<4;++i) r.push_back(uint8_t(sum>>(8*i)));
        r.insert(r.end(),file.begin(),file.begin()+m.header);
        r.insert(r.end(),file.begin()+m.bottom,file.end());
        if(keep) r.insert(r.end(),pads.begin(),pads.end());
        if(bmpRestore(candidate,r)!=file) return false;
        image=std::move(candidate);
        recipe=std::move(r);
        return true;
    } catch(...) {return false;}
}
} // namespace shp
