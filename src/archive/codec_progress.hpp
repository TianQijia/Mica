#pragma once
#include "../image/native/codec_progress.hpp"
#include <webp/encode.h>

namespace shp {
inline int reportWebPProgress(int percent,const WebPPicture* pic){
    if(auto *c=static_cast<CodecProgress*>(pic->user_data))c->send("还原 WebP",percent*.01);
    return 1;
}
}
