// WBP1 embeds a complete lossless VP8L stream after the common SHC prefix.
// SRA1 preserves alpha separately, including RGB that would otherwise be hidden.
#include "../../common/image_limits.hpp"
#include "../../archive/formats/webp_progress.hpp"
#include <webp/decode.h>
#include <webp/encode.h>
#include <cstring>

namespace {
constexpr size_t prefix=16,limit=512u*1024*1024-8;
uint32_t get(const uint8_t* p){
    return p[0]|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;
}
void put(uint8_t* p,uint32_t v){for(int j=0;j<4;++j)p[j]=uint8_t(v>>(8*j));}
bool valid(int threads,int w,int h){
    return threads>=1 && threads<=8 && shlimit::dimensions(w,h) &&
           w<=WEBP_MAX_DIMENSION && h<=WEBP_MAX_DIMENSION;
}
int writePart(const uint8_t* data,size_t n,const WebPPicture* picture){
    const auto* writer=static_cast<const WebPMemoryWriter*>(picture->custom_ptr);
    return n<=limit-writer->size && WebPMemoryWrite(data,n,picture);
}
}

extern "C" int wbp_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size){
    if(!out || !size)return 1;
    *out=nullptr;*size=0;
    if(!rgb || mode || !valid(threads,w,h))return 1;
    WebPConfig config;
    WebPPicture picture;
    if(!WebPConfigInit(&config) || !WebPConfigLosslessPreset(&config,4) || !WebPPictureInit(&picture))return 2;
    config.thread_level=threads>1;
    picture.use_argb=1;
    picture.width=w;picture.height=h;
    WebPMemoryWriter writer;
    WebPMemoryWriterInit(&writer);
    picture.custom_ptr=&writer;
    picture.writer=writePart;
    if(shp::currentCodecProgress){
        picture.progress_hook=shp::reportWebPProgress;
        picture.user_data=shp::currentCodecProgress;
    }
    uint8_t header[prefix]={'W','B','P','1'};
    put(header+8,w);put(header+12,h);
    const bool ok=writePart(header,prefix,&picture) && WebPPictureImportRGB(&picture,rgb,3*w) &&
                  WebPEncode(&config,&picture);
    WebPPictureFree(&picture);
    if(!ok){WebPMemoryWriterClear(&writer);return 2;}
    *out=writer.mem;*size=writer.size;return 0;
}

extern "C" int wbp_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb){
    if(!src || !rgb || !valid(threads,w,h) || size<prefix+20 || size>limit ||
       std::memcmp(src,"WBP1",4) || get(src+4) || get(src+8)!=unsigned(w) || get(src+12)!=unsigned(h))return 1;
    src+=prefix;size-=prefix;
    if(std::memcmp(src,"RIFF",4) || get(src+4)!=size-8 || std::memcmp(src+8,"WEBPVP8L",8))return 1;
    WebPBitstreamFeatures info{};
    if(WebPGetFeatures(src,size,&info)!=VP8_STATUS_OK || info.width!=w || info.height!=h ||
       info.has_alpha || info.has_animation || info.format!=2)return 1;
    return WebPDecodeRGBInto(src,size,rgb,size_t(w)*h*3,w*3)?0:2;
}
extern "C" void wbp_free(uint8_t* data){WebPFree(data);}
