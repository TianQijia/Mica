#pragma once
#include "../../common/weighted_progress.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#else
#include <unistd.h>
#endif
#include <vector>

namespace shp {
// Bytes for plain data, estimated working bytes for codecs. Each file owns
// one slot. Out-of-order workers advance it monotonically, never on a timer.
class Progress : private WeightedProgress {
    using Clock=std::chrono::steady_clock;
    int last=-1, low=0, high=100;
    bool machine=false, enabled=false;
#ifdef _WIN32
    HANDLE consoleHandle=INVALID_HANDLE_VALUE;
    DWORD savedMode=0;
    bool modeChanged=false, vt=false;
    size_t lastWidth=0;
    bool initConsole(){
        DWORD mode=0;
        const HANDLE h=GetStdHandle(STD_ERROR_HANDLE);
        if(!h || h==INVALID_HANDLE_VALUE || !GetConsoleMode(h,&mode))return false;
        consoleHandle=h;
        savedMode=mode;
        if(mode&ENABLE_VIRTUAL_TERMINAL_PROCESSING)vt=true;
        else if(SetConsoleMode(h,mode|ENABLE_VIRTUAL_TERMINAL_PROCESSING)){vt=true;modeChanged=true;}
        return true;
    }
    const bool tty=initConsole();
#else
    const bool tty=isatty(STDERR_FILENO);
    static constexpr auto clearLine="\r\033[K";
#endif
    std::mutex gate;
    Clock::time_point lastTime{};
    // Escape only at the TSV boundary. POSIX image queues can contain
    // line breaks, tabs and literal backslashes in a single filename.
    static std::string machineField(std::string_view value) {
        constexpr char hex[]="0123456789ABCDEF";
        std::string out;
        out.reserve(value.size());
        for(size_t i=0;i<value.size();++i) {
            unsigned char c=value[i];
            if(c=='\\') out+="\\\\";
            else if(c=='\t') out+="\\t";
            else if(c=='\n') out+="\\n";
            else if(c=='\r') out+="\\r";
            else if(c<32 || c==127) {
                out+="\\u00";
                out+=hex[c>>4];
                out+=hex[c&15];
            } else if(c==0xC2 && value.substr(i,2)=="\xC2\x85") {
                out+="\\u0085";
                ++i;
            } else if(c==0xE2 && (value.substr(i,3)=="\xE2\x80\xA8" ||
                                  value.substr(i,3)=="\xE2\x80\xA9")) {
                out+=value[i+2]=='\xA8'?"\\u2028":"\\u2029";
                i+=2;
            } else out+=value[i];
        }
        return out;
    }
    void emit(int percent,const char* stage,const std::string& name,bool force){
        percent=std::max(last,low+(high-low)*percent/100);
        auto now=Clock::now();
        if(!force&&last>=0&&now-lastTime<std::chrono::milliseconds(65))return;
        lastTime=now;last=percent;
        if(machine){
            std::fprintf(stderr,"SHP_PROGRESS\t%d\t%zu\t%zu\t%s\t%s\n",
                         percent,done,count,machineField(stage).c_str(),machineField(name).c_str());
        }else{
            std::string bar(percent/4,'#');bar.resize(25,'-');
#ifdef _WIN32
            if(tty&&!vt){
                char prefix[96];
                const int n=std::snprintf(prefix,sizeof(prefix),"[%s] %3d%%  %zu/%zu  ",
                                          bar.c_str(),percent,done,count);
                std::string text(n>0?size_t(n):0,'\0');
                if(n>0)text.assign(prefix,size_t(n));
                text+=stage;text+="  ";text+=name;
                const size_t pad=lastWidth>text.size()?lastWidth-text.size():0;
                lastWidth=percent<100?text.size():0;
                std::fprintf(stderr,"\r%s%*s%s",text.c_str(),int(pad),"",percent<100?"":"\n");
            }else{
                std::fprintf(stderr,"%s[%s] %3d%%  %zu/%zu  %s  %s%s",tty?"\r\033[K":"",
                             bar.c_str(),percent,done,count,stage,name.c_str(),tty&&percent<100?"":"\n");
            }
#else
            std::fprintf(stderr,"%s[%s] %3d%%  %zu/%zu  %s  %s%s",tty?clearLine:"",
                         bar.c_str(),percent,done,count,stage,name.c_str(),tty&&percent<100?"":"\n");
#endif
        }
        std::fflush(stderr);
    }
public:
    Progress(){
        auto val=std::getenv("SHPACK_PROGRESS");
        machine=val&&std::string(val)=="1";
        enabled=machine||tty;
    }
    ~Progress(){
#ifdef _WIN32
        if(modeChanged&&consoleHandle!=INVALID_HANDLE_VALUE)SetConsoleMode(consoleHandle,savedMode);
#endif
    }
    void finishLine(){
        std::lock_guard<std::mutex> l(gate);
        if(tty&&!machine&&last>=0&&last<100){
            std::fputc('\n',stderr);std::fflush(stderr);
            last=100;
#ifdef _WIN32
            lastWidth=0;
#endif
        }
    }
    void enable(){enabled=true;}
    bool active() const { return enabled; }
    // A viewer operation has already computed its counts and percentage.
    // This adapter only handles the legacy terminal/machine presentation.
    void present(int percent,size_t finished,size_t files,const char* stage,
                 const std::string& name,bool force,bool batch=false) {
        if (!enabled) return;
        std::lock_guard<std::mutex> l(gate);
        if (!percent && force) last=-1;
        if (machine && batch && finished>done) force=true;
        done=finished;
        count=files;
        emit(percent,stage,name,force || percent>last);
    }
    void phase(int percent,const char* stage,const std::string& name={}){
        if(!enabled)return;
        std::lock_guard<std::mutex> l(gate);emit(percent,stage,name,true);
    }
    void interval(int start,int finish){low=start;high=finish;}
    void reserve(size_t n,int end){
        if(enabled)reset(n,end);
    }
    void add(size_t id,double weight){
        if(!enabled)return;
        include(id,weight);
    }
    void step(size_t id,const std::string& name,const char* stage,double fraction,bool milestone=false){
        if(!enabled)return;
        std::lock_guard<std::mutex> l(gate);
        const int pct=advance(id,fraction);
        if(pct<0)return;
        // A stage entered just after a fast read can take seconds or
        // minutes. Let significant transitions through the rate limiter,
        // while still coalescing events from thousands of tiny files.
        const bool advanced=low+(high-low)*pct/100>last;
        emit(pct,stage,name,done==count||advanced||(milestone&&large(id)));
    }
};

// One progress stream is shared by the CPU and CUDA archive commands.
extern Progress progress;
}
