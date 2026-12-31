#pragma once
// In-memory standard-format references for the benchmark worker.
#include "../../src/engine/common/image_limits.hpp"
#include <cstdint>
#include <vector>
#include <png.h>
#include <jxl/decode.h>
#include <jxl/encode.h>
#include <jxl/resizable_parallel_runner.h>
#include <turbojpeg.h>
#include <webp/decode.h>
#include <webp/encode.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

namespace reference {
using Byte=std::uint8_t;
using Buf=std::vector<Byte>;
namespace detail {
inline uint32_t read32(const Byte* p) {
    return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;
}
inline void check(bool ok,const char* reason) {
    if(!ok)throw std::runtime_error(reason);
}
inline void shape(const std::string& name,int w,int h,int c) {
    check(shlimit::dimensions(w,h) && (c==3 || c==4),"Invalid benchmark pixel layout");
    if(name=="jpeg-q75")check(c==3,"JPEG Q75 needs RGB input");
    if(name=="webp-z4")check(w<=WEBP_MAX_DIMENSION && h<=WEBP_MAX_DIMENSION,"WebP dimensions exceeded");
}

inline Buf writePng(int w,int h,int c,const Byte* src) {
    png_image im{};
    im.version=PNG_IMAGE_VERSION;
    im.width=w;im.height=h;
    im.format=c==3?PNG_FORMAT_RGB:PNG_FORMAT_RGBA;
    size_t n=PNG_IMAGE_PNG_SIZE_MAX(im);
    Buf data(n);
    check(png_image_write_to_memory(&im,data.data(),&n,0,src,0,nullptr)!=0,"PNG encode failed");
    data.resize(n);
    return data;
}
inline Buf readPng(int w,int h,int c,const Buf& data) {
    struct Cursor {const Byte* p;size_t n;} input{data.data(),data.size()};
    const size_t stride=size_t(w)*c;
    Buf pixels(stride*h);
    auto* png=png_create_read_struct(PNG_LIBPNG_VER_STRING,nullptr,nullptr,nullptr);
    check(png!=nullptr,"Cannot create PNG decoder");
    auto* info=png_create_info_struct(png);
    if(!info || !input.n) {
        png_destroy_read_struct(&png,&info,nullptr);
        throw std::runtime_error("Missing PNG header");
    }
    if(setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png,&info,nullptr);
        throw std::runtime_error("PNG decode failed");
    }
    png_set_read_fn(png,&input,[](png_structp s,png_bytep dst,png_size_t count) {
        auto& in=*static_cast<Cursor*>(png_get_io_ptr(s));
        if(count>in.n)png_error(s,"Truncated PNG");
        std::memcpy(dst,in.p,count);in.p+=count;in.n-=count;
    });
    png_set_crc_action(png,PNG_CRC_ERROR_QUIT,PNG_CRC_ERROR_QUIT);
    png_read_info(png,info);
    if(png_get_image_width(png,info)!=unsigned(w) || png_get_image_height(png,info)!=unsigned(h) ||
       png_get_bit_depth(png,info)!=8 || png_get_color_type(png,info)!=(c==3?PNG_COLOR_TYPE_RGB:PNG_COLOR_TYPE_RGBA) ||
       png_get_interlace_type(png,info)!=PNG_INTERLACE_NONE || png_get_rowbytes(png,info)!=stride)
        png_error(png,"Unexpected PNG layout");
    for(int y=0;y<h;++y)png_read_row(png,pixels.data()+size_t(y)*stride,nullptr);
    png_read_end(png,nullptr);
    png_destroy_read_struct(&png,&info,nullptr);
    check(input.n==0,"Trailing PNG data");
    return pixels;
}

using Runner=std::unique_ptr<void,decltype(&JxlResizableParallelRunnerDestroy)>;
inline Runner pool(int w,int h) {
    Runner r(JxlResizableParallelRunnerCreate(nullptr),JxlResizableParallelRunnerDestroy);
    check(bool(r),"Cannot create JPEG XL runner");
    const auto count=std::min(8u,JxlResizableParallelRunnerSuggestThreads(w,h));
    if(count>1)JxlResizableParallelRunnerSetThreads(r.get(),count);
    return r;
}
inline Buf writeJxl(int effort,int w,int h,int c,const Byte* src) {
    auto runner=pool(w,h);
    std::unique_ptr<JxlEncoder,decltype(&JxlEncoderDestroy)> owner(JxlEncoderCreate(nullptr),JxlEncoderDestroy);
    auto* enc=owner.get();
    JxlBasicInfo info;
    JxlEncoderInitBasicInfo(&info);
    info.xsize=w;info.ysize=h;info.bits_per_sample=8;info.uses_original_profile=JXL_TRUE;
    if(c==4){info.num_extra_channels=1;info.alpha_bits=8;}
    JxlColorEncoding color;
    JxlColorEncodingSetToSRGB(&color,JXL_FALSE);
    check(enc && JxlEncoderSetParallelRunner(enc,JxlResizableParallelRunner,runner.get())==JXL_ENC_SUCCESS &&
          JxlEncoderSetBasicInfo(enc,&info)==JXL_ENC_SUCCESS &&
          JxlEncoderSetColorEncoding(enc,&color)==JXL_ENC_SUCCESS,"Cannot configure JPEG XL encoder");
    const JxlPixelFormat fmt{unsigned(c),JXL_TYPE_UINT8,JXL_NATIVE_ENDIAN,0};
    auto* frame=JxlEncoderFrameSettingsCreate(enc,nullptr);
    check(frame && JxlEncoderSetFrameLossless(frame,JXL_TRUE)==JXL_ENC_SUCCESS &&
          JxlEncoderFrameSettingsSetOption(frame,JXL_ENC_FRAME_SETTING_EFFORT,effort)==JXL_ENC_SUCCESS &&
          JxlEncoderFrameSettingsSetOption(frame,JXL_ENC_FRAME_SETTING_KEEP_INVISIBLE,1)==JXL_ENC_SUCCESS &&
          JxlEncoderAddImageFrame(frame,&fmt,src,size_t(w)*h*c)==JXL_ENC_SUCCESS,"JPEG XL encode failed");
    JxlEncoderCloseInput(enc);
    Buf bytes(65536);
    size_t used=0;
    for(;;) {
        auto* next=bytes.data()+used;
        size_t left=bytes.size()-used;
        auto status=JxlEncoderProcessOutput(enc,&next,&left);
        used=bytes.size()-left;
        if(status==JXL_ENC_SUCCESS){bytes.resize(used);return bytes;}
        check(status==JXL_ENC_NEED_MORE_OUTPUT && bytes.size()<=bytes.max_size()/2,"JPEG XL output failed");
        bytes.resize(bytes.size()*2);
    }
}
inline Buf readJxl(int w,int h,int c,const Buf& data) {
    auto runner=pool(w,h);
    std::unique_ptr<JxlDecoder,decltype(&JxlDecoderDestroy)> owner(JxlDecoderCreate(nullptr),JxlDecoderDestroy);
    auto* d=owner.get();
    check(d && JxlDecoderSetParallelRunner(d,JxlResizableParallelRunner,runner.get())==JXL_DEC_SUCCESS &&
          JxlDecoderSetKeepOrientation(d,JXL_TRUE)==JXL_DEC_SUCCESS &&
          JxlDecoderSubscribeEvents(d,JXL_DEC_BASIC_INFO|JXL_DEC_FULL_IMAGE|JXL_DEC_BOX)==JXL_DEC_SUCCESS &&
          JxlDecoderSetInput(d,data.data(),data.size())==JXL_DEC_SUCCESS,"Cannot configure JPEG XL decoder");
    JxlDecoderCloseInput(d);
    const JxlPixelFormat fmt{unsigned(c),JXL_TYPE_UINT8,JXL_NATIVE_ENDIAN,0};
    Buf pixels;
    bool complete=false;
    for(;;) {
        switch(JxlDecoderProcessInput(d)) {
        case JXL_DEC_BOX:break;
        case JXL_DEC_BASIC_INFO: {
            JxlBasicInfo info{};
            check(JxlDecoderGetBasicInfo(d,&info)==JXL_DEC_SUCCESS && info.xsize==unsigned(w) &&
                  info.ysize==unsigned(h) && !info.have_animation && info.num_color_channels==3 &&
                  info.bits_per_sample==8 && !info.exponent_bits_per_sample && info.num_extra_channels==unsigned(c-3) &&
                  info.alpha_bits==(c==4?8u:0u) && !info.alpha_exponent_bits && !info.alpha_premultiplied,
                  "Unexpected JPEG XL layout");
            pixels.resize(size_t(w)*h*c);
            break;
        }
        case JXL_DEC_NEED_IMAGE_OUT_BUFFER: {
            size_t bytes=0;
            check(!complete && !pixels.empty() && JxlDecoderImageOutBufferSize(d,&fmt,&bytes)==JXL_DEC_SUCCESS &&
                  bytes==pixels.size() && JxlDecoderSetImageOutBuffer(d,&fmt,pixels.data(),bytes)==JXL_DEC_SUCCESS,
                  "Invalid JPEG XL frame");
            break;
        }
        case JXL_DEC_FULL_IMAGE:
            check(!complete && !pixels.empty(),"Unexpected JPEG XL frame count");
            complete=true;
            break;
        case JXL_DEC_SUCCESS:
            check(complete && !JxlDecoderReleaseInput(d),"Incomplete or trailing JPEG XL data");
            return pixels;
        default:throw std::runtime_error("JPEG XL decode failed");
        }
    }
}

inline Buf writeWebp(int w,int h,int c,const Byte* src) {
    WebPConfig cfg;
    WebPPicture pic;
    check(WebPConfigInit(&cfg) && WebPConfigLosslessPreset(&cfg,4) && WebPPictureInit(&pic),
          "Cannot initialize WebP encoder");
    std::unique_ptr<WebPPicture,decltype(&WebPPictureFree)> cleanup(&pic,WebPPictureFree);
    cfg.exact=1;cfg.thread_level=1;
    pic.use_argb=1;pic.width=w;pic.height=h;
    Buf bytes;
    pic.custom_ptr=&bytes;
    pic.writer=[](const Byte* p,size_t n,const WebPPicture* image)->int {
        auto& dst=*static_cast<Buf*>(image->custom_ptr);
        try {if(n)dst.insert(dst.end(),p,p+n);return 1;}catch(...){return 0;}
    };
    const auto importPixels=c==3?WebPPictureImportRGB:WebPPictureImportRGBA;
    check(importPixels(&pic,src,w*c) && WebPEncode(&cfg,&pic),"WebP encode failed");
    return bytes;
}
inline Buf readWebp(int w,int h,int c,const Buf& data) {
    const auto* p=data.data();
    const size_t n=data.size();
    WebPBitstreamFeatures f{};
    check(n>=20 && !std::memcmp(p,"RIFF",4) && read32(p+4)==n-8 && !std::memcmp(p+8,"WEBPVP8L",8) &&
          size_t(read32(p+16))+(p[16]&1)==n-20 && WebPGetFeatures(p,n,&f)==VP8_STATUS_OK &&
          f.width==w && f.height==h && f.format==2 && !f.has_animation && (c==4 || !f.has_alpha),
          "Unexpected WebP layout or length");
    Buf pixels(size_t(w)*h*c);
    const auto readPixels=c==3?WebPDecodeRGBInto:WebPDecodeRGBAInto;
    check(readPixels(p,n,pixels.data(),pixels.size(),w*c)!=nullptr,"WebP decode failed");
    return pixels;
}

using Jpeg=std::unique_ptr<void,decltype(&tj3Destroy)>;
inline Buf writeJpeg(int w,int h,const Byte* src) {
    Jpeg enc(tj3Init(TJINIT_COMPRESS),tj3Destroy);
    size_t bytes=tj3JPEGBufSize(w,h,TJSAMP_420);
    check(enc && bytes && bytes!=size_t(-1) && !tj3Set(enc.get(),TJPARAM_QUALITY,75) &&
          !tj3Set(enc.get(),TJPARAM_SUBSAMP,TJSAMP_420) && !tj3Set(enc.get(),TJPARAM_NOREALLOC,1),
          "Cannot configure JPEG encoder");
    Buf data(bytes);
    auto* p=data.data();
    check(!tj3Compress8(enc.get(),src,w,0,h,TJPF_RGB,&p,&bytes) &&
          p==data.data() && bytes<=data.size(),"JPEG encode failed");
    data.resize(bytes);
    return data;
}
// TurboJPEG normally stops at the first EOI. Reject concatenated pictures
// and trailing data as well, skipping complete length-prefixed segments.
inline bool oneJpeg(const Byte* p,size_t n) {
    if(n<4 || p[0]!=255 || p[1]!=216)return false;
    for(size_t i=2;i<n;) {
        const auto* marker=static_cast<const Byte*>(std::memchr(p+i,255,n-i));
        if(!marker)return false;
        i=size_t(marker-p)+1;
        while(i<n && p[i]==255)++i;
        if(i==n)return false;
        const Byte kind=p[i++];
        if(kind==0xd9)return i==n;
        if(kind==0xd8)return false;
        if(kind<2 || (kind>=0xd0 && kind<=0xd7))continue;
        if(n-i<2)return false;
        const size_t len=(p[i]<<8)|p[i+1];
        if(len<2 || len>n-i)return false;
        i+=len;
    }
    return false;
}
inline Buf readJpeg(int w,int h,const Buf& data) {
    Jpeg dec(tj3Init(TJINIT_DECOMPRESS),tj3Destroy);
    auto* d=dec.get();
    const auto* p=data.data();
    const size_t n=data.size();
    check(d && oneJpeg(p,n) &&
          !tj3Set(d,TJPARAM_STOPONWARNING,1) && !tj3DecompressHeader(d,p,n) &&
          tj3Get(d,TJPARAM_JPEGWIDTH)==w && tj3Get(d,TJPARAM_JPEGHEIGHT)==h &&
          tj3Get(d,TJPARAM_PRECISION)==8 && tj3Get(d,TJPARAM_SUBSAMP)==TJSAMP_420,
          "Unexpected JPEG layout or truncated stream");
    Buf pixels(size_t(w)*h*3);
    check(!tj3Decompress8(d,p,n,pixels.data(),0,TJPF_RGB),"JPEG decode failed");
    return pixels;
}
inline bool jxlName(const std::string& name) {
    return name=="jxl-e1" || name=="jxl-e3" || name=="jxl-e7";
}
} // namespace detail

inline Buf encode(const std::string& name,int w,int h,int channels,const Byte* pixels) {
    detail::shape(name,w,h,channels);
    detail::check(pixels!=nullptr,"Missing benchmark pixels");
    if(name=="png")return detail::writePng(w,h,channels,pixels);
    if(detail::jxlName(name))return detail::writeJxl(name.back()-'0',w,h,channels,pixels);
    if(name=="webp-z4")return detail::writeWebp(w,h,channels,pixels);
    if(name=="jpeg-q75")return detail::writeJpeg(w,h,pixels);
    throw std::runtime_error("Unknown reference format: "+name);
}
inline Buf decode(const std::string& name,int w,int h,int channels,const Buf& bytes) {
    detail::shape(name,w,h,channels);
    detail::check(!bytes.empty(),"Empty benchmark stream");
    if(name=="png")return detail::readPng(w,h,channels,bytes);
    if(detail::jxlName(name))return detail::readJxl(w,h,channels,bytes);
    if(name=="webp-z4")return detail::readWebp(w,h,channels,bytes);
    if(name=="jpeg-q75")return detail::readJpeg(w,h,bytes);
    throw std::runtime_error("Unknown reference format: "+name);
}
} // namespace reference
