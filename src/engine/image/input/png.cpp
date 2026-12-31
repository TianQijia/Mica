// Static PNG input, Studio output and row-by-row verification.
#include "readers.hpp"
#include <png.h>
#include <algorithm>
#include <stdexcept>

namespace shp {
namespace {
using namespace input;
struct PngCursor {const B* p; size_t n;};
void pngRead(png_structp s,png_bytep dst,png_size_t len) {
    auto& input=*static_cast<PngCursor*>(png_get_io_ptr(s));
    if(len>input.n) png_error(s,"truncated PNG");
    std::memcpy(dst,input.p,len);
    input.n-=len; input.p+=len;
}
void pngFail(png_structp s,const char*) { png_longjmp(s,1); }
void pngWarn(png_structp,const char*) {}
bool validSamples(uint32_t w,uint32_t h,const Bytes& rgb,const Bytes& alpha) {
    return shlimit::dimensions(w,h) && rgb.size()==size_t(w)*h*3 &&
           (alpha.empty() || alpha.size()==size_t(w)*h);
}
} // namespace

bool input::isPng(const Bytes& file) {
    return file.size()>=8 && !png_sig_cmp(file.data(),0,8);
}
void input::readPng(const Bytes& f,Raster& im) {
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

Bytes encodePng(uint32_t w,uint32_t h,const Bytes& rgb,const Bytes& alpha) {
    if(!validSamples(w,h,rgb,alpha))throw std::runtime_error("解码尺寸与像素数量不匹配。");
    png_image png{};png.version=PNG_IMAGE_VERSION;png.width=w;png.height=h;
    png.format=alpha.empty()?PNG_FORMAT_RGB:PNG_FORMAT_RGBA;
    Bytes rgba;
    if(!alpha.empty()){
        rgba.resize(alpha.size()*4);
        for(size_t i=0;i<alpha.size();++i){
            std::memcpy(rgba.data()+4*i,rgb.data()+3*i,3);
            rgba[4*i+3]=alpha[i];
        }
    }
    Bytes result(std::min<size_t>(PNG_IMAGE_PNG_SIZE_MAX(png),maxImageSourceBytes));
    for(unsigned flags:{unsigned(PNG_IMAGE_FLAG_FAST),0u}){
        auto attempt=png;
        attempt.flags=flags;
        size_t n=result.size();
        if(png_image_write_to_memory(&attempt,result.data(),&n,0,
                 rgba.empty()?rgb.data():rgba.data(),0,nullptr)){
            result.resize(n);
            return result;
        }
        // libpng reports the required size only for a short output buffer.
        // Retry standard compression once, reusing the same bounded buffer.
        if(n<=result.size())throw std::runtime_error("无法生成 PNG。");
    }
    throw std::runtime_error("还原的 PNG 超过 512 MiB。");
}

bool verifyPng(const Bytes& file,uint32_t w,uint32_t h,const Bytes& rgb,const Bytes& alpha) {
    // The SHC decode already reserved the image working set. Read back one
    // row at a time, without re-budgeting the live image and PNG as new input.
    if(!validSamples(w,h,rgb,alpha) || file.empty() || file.size()>maxBytes)return false;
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
} // namespace shp
