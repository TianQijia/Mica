#pragma once
// Strip scheduling, palette selection and shared SHC band framing.
#include "range.hpp"
#include <atomic>
#include <thread>

namespace shcodec {
inline constexpr size_t turHeader=20;
inline constexpr int maxBands=64;

// Each strip owns its probability tables and its output. Threads share only
// the read-only input and a ticket counter. Joining is safe on partial startup.
template<class Job>
bool parallel(int threads,int bands,Job&& execute) {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    // The file:// viewer runs a regular Web Worker, without SharedArrayBuffer.
    try { for(int i=0;i<bands;++i) execute(i); } catch(...) { return false; }
    return true;
#else
    std::atomic<int> next{0};
    std::atomic<bool> failed{false};
    auto worker=[&] {
        try {
            for(;;) {
                const int i=next.fetch_add(1,std::memory_order_relaxed);
                if(i>=bands || failed.load(std::memory_order_relaxed)) break;
                execute(i);
            }
        } catch(...) { failed.store(true); }
    };
    std::array<std::thread,7> pool;
    try {
        for(int j=1;j<std::min(threads,bands);++j) pool[j-1]=std::thread(worker);
    } catch(...) { /* The caller can finish any unclaimed strips. */ }
    worker();
    for(auto& t:pool) if(t.joinable()) t.join();
    return !failed;
#endif
}

struct Predictor {
    // Fixed-point normalized gradient update, Q10 coefficients.
    int16_t coef[16]{};
    inline int predict(const int* features) const {
        int correction=0;
        for(int k=0;k<16;++k) correction+=coef[k]*features[k];
        return correction;
    }
    inline void fit(int diff,const int* features) {
        int norm=128;
        for(int k=0;k<16;++k) norm+=features[k]*features[k];
        const int rate=std::clamp(diff,-24576,24576)*128/norm;
        for(int k=0;k<16;++k)
            coef[k]=int16_t(std::clamp(int(coef[k])+((rate*features[k]+512)>>10),-1536,1536));
    }
};
struct FastModel {
    Predictor fit[64];
    Distribution mag[4][3][27];
    Frequency sign[5][7][6][3];
};

// Small sets of flat colors are represented once, followed by an adaptive
// left/top prediction of the palette index in each row.
struct Palette {
    std::array<uint32_t,256> rgb{};
    std::array<int,512> slots{};
    int count=0;
    static uint32_t get(const uint8_t* p) {
        return p[0] | (uint32_t(p[1])<<8) | (uint32_t(p[2])<<16);
    }
    int slot(uint32_t key) const {
        int i=int((key*2654435761u)>>23);
        while(slots[i] && rgb[slots[i]-1]!=key) i=(i+1)&511;
        return i;
    }
    bool collect(const uint8_t* px,size_t n) {
        for(size_t j=0;j<n;++j) {
            uint32_t key=get(px+j*3);
            int i=slot(key);
            if(!slots[i]) {
                if(count==256) {count=0;return false;}
                rgb[count]=key;
                slots[i]=++count;
            }
        }
        return true;
    }
    template<class IO>
    void apply(IO& io,int w,int h,const uint8_t* src,uint8_t* dst) const {
        Frequency match[8],top[8],tree[256];
        std::vector<int> above(w);
        int bits=0;
        while((1<<bits)<count) ++bits;
        for(int y=0;y<h;++y) {
            int left=0,corner=0;
            for(int x=0;x<w;++x) {
                size_t j=3*(size_t(y)*w+x);
                int expected=0,up=above[x],id;
                if constexpr(IO::writing) expected=slots[slot(get(src+j))]-1;
                const int context=(left==up)+2*(left==corner)+4*(up==corner);
                if(io.bit(match[context],expected==left)) id=left;
                else if(left!=up && io.bit(top[context],expected==up)) id=up;
                else {
                    int node=1;
                    for(int b=bits-1;b>=0;--b)
                        node=node*2+io.bit(tree[node],(expected>>b)&1);
                    id=node-(1<<bits);
                    if(id>=count) throw 1;
                }
                if constexpr(!IO::writing)
                    for(int k=0;k<3;++k) dst[j+k]=uint8_t(rgb[id]>>(8*k));
                corner=up;
                left=above[x]=id;
            }
        }
    }
};

inline int choose(const uint8_t* data,size_t n) {
    size_t clean=0;
    for(size_t i=0;i<n;i+=17)
        clean+=((data[i*3]&data[i*3+1]&data[i*3+2])==255);
    return clean*34>n;
}

inline bool validHeader(const char* tag,int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    return src && rgb && valid(w,h) && threads>=1 && threads<=8 && size>=turHeader &&
        !std::memcmp(src,tag,4) && !get32(src+4) && get32(src+8)==unsigned(w) && get32(src+12)==unsigned(h);
}
} // namespace shcodec
