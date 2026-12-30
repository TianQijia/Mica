#pragma once
#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <webp/encode.h>
namespace shp {
// Report actual work within an image. Callbacks are scoped to the current
// file. WebP may invoke one on a worker, so pass its address with the picture.
struct CodecProgress {
    using Callback=std::function<void(const char*,double)>;
    Callback update;
    CodecProgress* previous;
    explicit CodecProgress(Callback fn);
    CodecProgress(const char* name,unsigned index,unsigned count,double start=0,double length=1);
    ~CodecProgress();
    CodecProgress(const CodecProgress&)=delete;
    void send(const char* stage,double fraction) const noexcept {
        try { update(stage,std::clamp(fraction,0.,1.)); }
        catch(...){ /* A progress report cannot invalidate a file. */ }
    }
};
inline thread_local CodecProgress* currentCodecProgress=nullptr;
inline CodecProgress::CodecProgress(Callback fn)
    :update(std::move(fn)),previous(currentCodecProgress){currentCodecProgress=this;}
// Each candidate restarts its local counter at zero. Allocate separate
// intervals so a previous failed attempt cannot mask later progress.
inline CodecProgress::CodecProgress(const char* name,unsigned index,unsigned count,double start,double length)
    :CodecProgress([parent=currentCodecProgress,name,index,count,start,length](const char*,double part){
        if(!parent)return;
        const auto stage=std::string(name)+" "+std::to_string(index+1)+"/"+std::to_string(count)
                         +" · "+std::to_string(int(100*part))+"%";
        parent->send(stage.c_str(),start+length*(index+part)/count);
    }){send(name,0);}
inline CodecProgress::~CodecProgress(){currentCodecProgress=previous;}
inline void reportCodecProgress(const char* stage,double fraction) noexcept {
    if(currentCodecProgress)currentCodecProgress->send(stage,fraction);
}
inline int reportWebPProgress(int percent,const WebPPicture* pic){
    if(auto *c=static_cast<CodecProgress*>(pic->user_data))c->send("还原 WebP",percent*.01);
    return 1;
}
}
