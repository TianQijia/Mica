#pragma once
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#include <vector>

namespace shp {
// Bytes for plain data, estimated working bytes for codecs. Each file owns
// one slot. Out-of-order workers advance it monotonically, never on a timer.
class Progress{
    using Clock=std::chrono::steady_clock;
    struct Slot{double weight=0, fraction=0;};
    std::vector<Slot> slots;
    double total=0, completed=0;
    size_t count=0,done=0;
    int endOfWork=95, last=-1, low=0, high=100;
    bool machine=false, enabled=false;
#ifdef _WIN32
    const bool tty=_isatty(_fileno(stderr))!=0;
    static constexpr auto clearLine="\r";
#else
    const bool tty=isatty(STDERR_FILENO);
    static constexpr auto clearLine="\r\033[K";
#endif
    std::mutex gate;
    Clock::time_point lastTime{};
    void emit(int percent,const char* stage,const std::string& name,bool force){
        percent=std::max(last,low+(high-low)*percent/100);
        auto now=Clock::now();
        if(!force&&last>=0&&now-lastTime<std::chrono::milliseconds(65))return;
        lastTime=now;last=percent;
        if(machine){
            std::fprintf(stderr,"SHP_PROGRESS\t%d\t%zu\t%zu\t%s\t%s\n",
                         percent,done,count,stage,name.c_str());
        }else{
            std::string bar(percent/4,'#');bar.resize(25,'-');
            std::fprintf(stderr,"%s[%s] %3d%%  %zu/%zu  %s  %s%s",tty?clearLine:"",
                         bar.c_str(),percent,done,count,stage,name.c_str(),tty&&percent<100?"":"\n");
        }
        std::fflush(stderr);
    }
public:
    Progress(){
        auto val=std::getenv("SHPACK_PROGRESS");
        machine=val&&std::string(val)=="1";
        enabled=machine||tty;
    }
    void enable(){enabled=true;}
    void phase(int percent,const char* stage,const std::string& name={}){
        if(!enabled)return;
        std::lock_guard<std::mutex> l(gate);emit(percent,stage,name,true);
    }
    void interval(int start,int finish){low=start;high=finish;}
    void reserve(size_t n,int end){
        if(enabled){slots.assign(n,{});endOfWork=end;total=completed=0;count=done=0;}
    }
    void add(size_t id,double weight){
        if(!enabled)return;
        auto& s=slots.at(id);s.weight=std::max(4096.0,weight);total+=s.weight;++count;
    }
    void step(size_t id,const std::string& name,const char* stage,double fraction,bool milestone=false){
        if(!enabled)return;
        std::lock_guard<std::mutex> l(gate);
        auto& s=slots.at(id);
        fraction=std::clamp(fraction,0.0,1.0);
        if(!s.weight||fraction<=s.fraction)return;
        completed+=(fraction-s.fraction)*s.weight;
        s.fraction=fraction;
        if(fraction==1.0)++done;
        const int pct=1+int((endOfWork-1)*std::min(1.0,completed/total));
        // A stage entered just after a fast read can take seconds or
        // minutes. Let significant transitions through the rate limiter,
        // while still coalescing events from thousands of tiny files.
        const bool advanced=low+(high-low)*pct/100>last;
        emit(pct,stage,name,done==count||advanced||(milestone&&s.weight>=total/64));
    }
};
}
