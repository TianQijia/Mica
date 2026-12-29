#pragma once
#include <functional>
#include <webp/encode.h>
namespace shp {
// WebP's native progress hook runs during WebPEncode, including -m 6 trials.
// Each encoder has its own callback; the library may invoke it on a worker.
struct CodecProgress {
    std::function<void(int)> update;
    CodecProgress* previous;
    explicit CodecProgress(std::function<void(int)> fn);
    ~CodecProgress();
    CodecProgress(const CodecProgress&)=delete;
};
inline thread_local CodecProgress* currentCodecProgress=nullptr;
inline CodecProgress::CodecProgress(std::function<void(int)> fn)
    :update(std::move(fn)),previous(currentCodecProgress){currentCodecProgress=this;}
inline CodecProgress::~CodecProgress(){currentCodecProgress=previous;}
inline int reportWebPProgress(int percent,const WebPPicture* pic){
    if(auto *c=static_cast<CodecProgress*>(pic->user_data)){
        try{c->update(percent);}catch(...){ /* UI reporting cannot invalidate a file. */ }
    }
    return 1;
}
}
