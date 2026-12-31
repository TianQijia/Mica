#include "jxl.hpp"
#include "../../common/image_limits.hpp"
#include <jxl/decode.h>
#include <jxl/encode.h>
#include <jxl/resizable_parallel_runner.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>

bool shjxl::matches(const uint8_t* data,size_t size) noexcept {
    if(!data || size<2)return false;
    const auto sig=JxlSignatureCheck(data,size);
    return sig==JXL_SIG_CODESTREAM || sig==JXL_SIG_CONTAINER;
}

namespace {
constexpr size_t maxBytes=512u*1024*1024, prefix=16, maxStream=maxBytes-8;
constexpr const char* invalid="JPEG XL 数据不完整或格式异常";
constexpr const char* multi="JPEG XL 多帧、动画或含附加通道";

uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;
}
void put32(uint8_t* p,uint32_t n) {
    for(int i=0;i<4;++i)p[i]=uint8_t(n>>(8*i));
}
bool validEffort(uint32_t effort) {return effort==1 || effort==3 || effort==7;}

// Per-call runner. Its count includes the calling thread. libjxl suggests
// roughly one thread per 256 x 256 group, so thumbnails stay single-threaded.
using Runner=std::unique_ptr<void,decltype(&JxlResizableParallelRunnerDestroy)>;
Runner makeRunner(int threads) {
    return Runner(threads>1?JxlResizableParallelRunnerCreate(nullptr):nullptr,
                  JxlResizableParallelRunnerDestroy);
}
void start(const Runner& runner,int threads,uint32_t w,uint32_t h) {
    if(!runner)return;
    const auto count=std::min<uint32_t>(threads,JxlResizableParallelRunnerSuggestThreads(w,h));
    if(count<=1)return;
    // Leave headroom for per-worker scratch space. An image already
    // admitted by the caller can still proceed on the calling thread.
    if(shlimit::budgetBytes()<shlimit::estimate(uint64_t(w)*h)+64*shlimit::MiB)return;
    JxlResizableParallelRunnerSetThreads(runner.get(),count);
}

template<class Prepare>
void readJxl(const uint8_t* data,size_t size,int threads,uint32_t channels,Prepare prepare) {
    if(size>maxBytes || !shjxl::matches(data,size))throw invalid;
    auto runner=makeRunner(threads);
    std::unique_ptr<JxlDecoder,decltype(&JxlDecoderDestroy)> owner(JxlDecoderCreate(nullptr),JxlDecoderDestroy);
    auto* d=owner.get();
    // Keep stored scan order. Request box events to process metadata after
    // the last image without extracting or decompressing metadata into RAM.
    if(!d || (runner && JxlDecoderSetParallelRunner(d,JxlResizableParallelRunner,runner.get())!=JXL_DEC_SUCCESS) ||
       JxlDecoderSetKeepOrientation(d,JXL_TRUE)!=JXL_DEC_SUCCESS ||
       JxlDecoderSubscribeEvents(d,JXL_DEC_BASIC_INFO|JXL_DEC_FULL_IMAGE|JXL_DEC_BOX)!=JXL_DEC_SUCCESS ||
       JxlDecoderSetInput(d,data,size)!=JXL_DEC_SUCCESS)throw invalid;
    JxlDecoderCloseInput(d);
    const JxlPixelFormat format{channels,JXL_TYPE_UINT8,JXL_NATIVE_ENDIAN,0};
    uint8_t* pixels=nullptr;
    size_t expected=0;
    bool complete=false;
    for(;;) {
        switch(JxlDecoderProcessInput(d)) {
        case JXL_DEC_BOX:
            break;
        case JXL_DEC_BASIC_INFO: {
            JxlBasicInfo info{};
            if(JxlDecoderGetBasicInfo(d,&info)!=JXL_DEC_SUCCESS)throw invalid;
            if(info.have_animation || info.num_extra_channels!=(info.alpha_bits?1u:0u))throw multi;
            if(info.bits_per_sample>8 || info.exponent_bits_per_sample ||
               info.alpha_bits>8 || info.alpha_exponent_bits)throw "JPEG XL 高位深或浮点图像";
            if(info.alpha_premultiplied)throw "JPEG XL 使用预乘透明度，保留原件";
            if(!shlimit::dimensions(info.xsize,info.ysize))
                throw std::runtime_error(shlimit::reason(info.xsize,info.ysize,size));
            pixels=prepare(info);
            expected=size_t(info.xsize)*info.ysize*channels;
            start(runner,threads,info.xsize,info.ysize);
            break;
        }
        case JXL_DEC_NEED_IMAGE_OUT_BUFFER: {
            if(complete)throw multi;
            size_t bytes=0;
            if(!pixels || JxlDecoderImageOutBufferSize(d,&format,&bytes)!=JXL_DEC_SUCCESS ||
               bytes!=expected || JxlDecoderSetImageOutBuffer(d,&format,pixels,bytes)!=JXL_DEC_SUCCESS)
                throw invalid;
            break;
        }
        case JXL_DEC_FULL_IMAGE:
            if(complete)throw multi;
            complete=true;
            break;
        case JXL_DEC_SUCCESS:
            if(!complete || JxlDecoderReleaseInput(d))throw invalid;
            return;
        default:
            throw invalid;
        }
    }
}

// Write straight into the allocation transferred to the caller. Leave room
// for the SHC checksums and at least 32 writable bytes per libjxl output call.
bool output(JxlEncoder* encoder,int effort,int w,int h,uint8_t** out,size_t* size) {
    struct Buffer {
        uint8_t* data=nullptr;
        ~Buffer(){std::free(data);}
    } buffer;
    size_t capacity=65536,used=prefix;
    for(;;) {
        auto* p=static_cast<uint8_t*>(std::realloc(buffer.data,capacity));
        if(!p)return false;
        buffer.data=p;
        auto* next=p+used;
        size_t available=capacity-used;
        const auto status=JxlEncoderProcessOutput(encoder,&next,&available);
        used=capacity-available;
        if(used>maxStream)return false;
        if(status==JXL_ENC_SUCCESS) {
            if(used<=prefix)return false;
            std::memcpy(p,"JXL1",4);
            put32(p+4,effort);put32(p+8,w);put32(p+12,h);
            *out=std::exchange(buffer.data,nullptr);*size=used;
            return true;
        }
        if(status!=JXL_ENC_NEED_MORE_OUTPUT || capacity==maxStream+32)return false;
        capacity=std::min(capacity*2,maxStream+32);
    }
}
}

bool shjxl::decode(const uint8_t* data,size_t size,uint32_t& w,uint32_t& h,
                   std::vector<uint8_t>& rgba,std::string& reason) {
    reason.clear();
    try {
        std::vector<uint8_t> result;
        readJxl(data,size,8,4,[&](const JxlBasicInfo& info) {
            w=info.xsize; h=info.ysize;
            if(!shlimit::fits(w,h,size))throw std::runtime_error(shlimit::reason(w,h,size));
            result.resize(size_t(w)*h*4);
            return result.data();
        });
        rgba.swap(result);
        return true;
    } catch(const char* message) {reason=message;}
      catch(const std::runtime_error& error) {reason=error.what();}
      catch(...) {reason="JPEG XL 解码或内存分配失败";}
    w=h=0;
    rgba.clear();
    return false;
}

extern "C" int jxl_decode(int threads,const uint8_t* data,size_t size,int w,int h,uint8_t* rgb) {
    if(!data || !rgb || threads<1 || threads>8 || !shlimit::dimensions(w,h) ||
       size<=prefix || size>maxStream || std::memcmp(data,"JXL1",4) ||
       !validEffort(get32(data+4)) || get32(data+8)!=uint32_t(w) || get32(data+12)!=uint32_t(h))return 1;
    try {
        // The enclosing SHC already budgeted and allocated this RGB buffer.
        readJxl(data+prefix,size-prefix,threads,3,[&](const JxlBasicInfo& info) {
            if(info.xsize!=uint32_t(w) || info.ysize!=uint32_t(h) || info.bits_per_sample!=8 ||
               info.num_color_channels!=3 || info.num_extra_channels || !info.uses_original_profile ||
               info.orientation!=JXL_ORIENT_IDENTITY)throw invalid;
            return rgb;
        });
        return 0;
    } catch(...) {return 2;}
}

extern "C" int jxl_encode(int effort,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size)return 1;
    *out=nullptr;*size=0;
    if(!rgb || !validEffort(effort) || threads<1 || threads>8 || !shlimit::dimensions(w,h))return 1;
    try {
        auto runner=makeRunner(threads);
        start(runner,threads,w,h);
        std::unique_ptr<JxlEncoder,decltype(&JxlEncoderDestroy)> owner(JxlEncoderCreate(nullptr),JxlEncoderDestroy);
        auto* enc=owner.get();
        if(!enc || (runner && JxlEncoderSetParallelRunner(enc,JxlResizableParallelRunner,runner.get())!=JXL_ENC_SUCCESS))
            return 2;
        JxlBasicInfo info;
        JxlEncoderInitBasicInfo(&info);
        info.xsize=w;info.ysize=h;
        info.bits_per_sample=8;
        info.uses_original_profile=JXL_TRUE;
        JxlColorEncoding color;
        JxlColorEncodingSetToSRGB(&color,JXL_FALSE);
        if(JxlEncoderSetBasicInfo(enc,&info)!=JXL_ENC_SUCCESS ||
           JxlEncoderSetColorEncoding(enc,&color)!=JXL_ENC_SUCCESS)return 2;
        auto* frame=JxlEncoderFrameSettingsCreate(enc,nullptr);
        const JxlPixelFormat format{3,JXL_TYPE_UINT8,JXL_NATIVE_ENDIAN,0};
        if(!frame || JxlEncoderSetFrameLossless(frame,JXL_TRUE)!=JXL_ENC_SUCCESS ||
           JxlEncoderFrameSettingsSetOption(frame,JXL_ENC_FRAME_SETTING_EFFORT,effort)!=JXL_ENC_SUCCESS ||
           JxlEncoderAddImageFrame(frame,&format,rgb,size_t(w)*h*3)!=JXL_ENC_SUCCESS)return 2;
        JxlEncoderCloseInput(enc);
        return output(enc,effort,w,h,out,size)?0:2;
    } catch(...) {return 2;}
}
extern "C" void jxl_free(uint8_t* data){std::free(data);}
