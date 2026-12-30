#pragma once
#include <algorithm>
#include <functional>
#include <string>
#include <utility>
namespace shp {
// Report actual work within an image. Callbacks are scoped to the current
// file. A worker needs an explicit reference to its caller's callback.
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

// Count completed channel samples on the caller's thread. Row codecs report
// after a scanline, pyramid codecs after a batch (including any lane joins).
// Limit callback traffic even on narrow images. A standalone codec or SDK
// without a listener does no reporting and needs no GUI or archive runtime.
class CodecWork {
    static constexpr unsigned interval=65536;
    CodecProgress* const sink=currentCodecProgress;
    const char* const name;
    const unsigned total;
    unsigned done=0,next=interval;
public:
    CodecWork(const char* stage,int w,int h) noexcept:name(stage),total(3u*w*h){}
    void advance(unsigned count) noexcept {
        if(!sink)return;
        done+=count;
        if(done<next&&done<total)return;
        next=done+interval;
        sink->send(name,double(done)/total);
    }
};
}
