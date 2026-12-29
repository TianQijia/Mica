// TUR1. Reuse DEN1's sparse ink model and ADA2's integer range coding primitives.
#define dense_internal_ada_encode tur_private_ada_encode
#define dense_internal_ada_decode tur_private_ada_decode
#define dense_internal_ada_free tur_private_ada_free
#define den_encode tur_private_den_encode
#define den_decode tur_private_den_decode
#define den_free tur_private_den_free
#include "dense.cpp"
#undef den_encode
#undef den_decode
#undef den_free
#undef dense_internal_ada_encode
#undef dense_internal_ada_decode
#undef dense_internal_ada_free
#include <atomic>
#include <thread>

namespace {
constexpr size_t turHeader=20;
constexpr int maxBands=64;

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

template<int C,class IO>
void plane(IO& io,int w,int h,const uint8_t* src,uint8_t* dst,int16_t* green,
           int16_t* red,int16_t* values,int16_t* errors) {
    auto model=std::make_unique<FastModel>();
    auto& m=*model;
    constexpr int order[]={1,0,2};
    const int d=w+4;
    for(int y=0;y<h;++y) {
        const int start=(y+2)*d+2;
        for(int x=0;x<w;++x) {
            const int pos=3*(w*y+x)+order[C];
            const auto* g=green+start+x;
            const auto* r=red+start+x;
            int16_t* a=values+start+x;
            int16_t* e=errors+start+x;
            const int l=a[-1], t=a[-d], ul=a[-d-1], ur=a[-d+1];
            const int med=std::clamp(l+t-ul,std::min(l,t),std::max(l,t));
            const int base=C?g[0]+med:med;
            const int dx=l-a[-2], dy=t-a[-d*2];
            const int ax=std::abs(t-ul)+std::abs(dx),ay=std::abs(l-ul)+std::abs(dy);
            const int rough=ax+ay;
            const int eg=C ? g[0]-std::clamp<int>(g[-1]+g[-d]-g[-d-1],std::min(g[-1],g[-d]),std::max(g[-1],g[-d])) : 0;
            const int energy=rough+4*(std::abs(e[-1])+std::abs(e[-d]))+
                              2*(std::abs(e[-d-1])+std::abs(e[-d+1]));
            const int texture=(rough>4)+(rough>24)+(rough>80);
            const int edge=ax>2*ay ? 0:ay>2*ax ? 1:((l-ul)*(t-ul)>0?2:3);
            const int select=edge+4*(texture+4*(int(std::abs(eg)>6)+2*(base>249 || base<6)));
            auto& expert=m.fit[select];
            // Extra taps exploit complete preceding planes, including right and below.
            const int f[16]={l-med,t-med,ul-med,ur-med,dx,dy,e[-1],e[-d],
                e[-d-1],e[-d+1],C?g[0]-g[-1]:t-a[-2*d-1],C?g[0]-g[-d]:t-a[-2*d+1],
                C?g[0]-g[-d-1]:ul-a[-d-2],C?g[0]-g[-d+1]:ur-a[-d+2],
                C==2?r[0]-r[-1]:C?g[0]-g[1]:e[-2],
                C==2?r[0]-r[-d]:C?g[0]-g[d]:e[-2*d]};
            const int delta=expert.predict(f);
            const int p=std::clamp(base+((delta+512)>>10),0,255);
            int value=0;
            if constexpr(IO::writing) value=src[pos];
            const int level=bucket(energy+std::abs(base-p)*4);
            const int category=C ? (std::abs(eg)>0)+(std::abs(eg)>3)+(std::abs(eg)>12) : 0;
            const int boundary=(p==0||p==255)?1:l==t&&l==ul?2:0;
            int mag=m.mag[category][boundary][level].code(io,std::abs(value-p));
            int diff=0;
            if(mag) {
                if(mag>std::min(p,255-p)) diff=p<128?mag:-mag;
                else {
                    const int tendency=(eg!=0)?1+(eg>0):(base!=p?3+(base>p):0);
                    const int frac=(delta+512)&1023;
                    auto& s=m.sign[tendency][level/4][(frac*6)>>10][std::min(mag-1,2)];
                    diff=io.bit(s,value<p)?-mag:mag;
                }
            }
            const int result=p+diff;
            if constexpr(!IO::writing) {
                if(unsigned(result)>255u) throw 1;
                dst[pos]=uint8_t(result);
            }
            a[0]=int16_t(result-(C ? g[0]:0));
            e[0]=int16_t(diff);
            expert.fit((result-base)*1024-delta,f);
        }
    }
}
template<class IO>
void color(IO& io,int w,int h,const uint8_t* src,uint8_t* dst) {
    const size_t n=size_t(w+4)*(h+4);
    std::vector<int16_t> memory(n*4);
    auto *g=memory.data(),*r=g+n,*b=r+n,*e=b+n;
    // G, then R-G, then B-G. Each uses only already restored samples.
    plane<0>(io,w,h,src,dst,g,r,g,e);
    plane<1>(io,w,h,src,dst,g,r,r,e);
    plane<2>(io,w,h,src,dst,g,r,b,e);
}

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

template<class IO>
void band(IO& io,const Palette& palette,int method,int w,int h,int idx,int count,const uint8_t* src,uint8_t* dst) {
    const int y=idx*h/count,rows=(idx+1)*h/count-y;
    const size_t offset=size_t(w)*y*3;
    if constexpr(IO::writing) src+=offset; else dst+=offset;
    if(method==2) palette.apply(io,w,rows,src,dst);
    else if(method==1) ink(io,w,rows,src,dst);
    else color(io,w,rows,src,dst);
}

int choose(const uint8_t* data,size_t n) {
    size_t clean=0;
    for(size_t i=0;i<n;i+=17)
        clean+=((data[i*3]&data[i*3+1]&data[i*3+2])==255);
    return clean*34>n;
}
}
extern "C" int tur_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size) return 1;
    *out=nullptr; *size=0;
    if(!rgb || !valid(w,h) || mode!=0 || threads<1 || threads>8) return 1;
    try {
        const size_t n=size_t(w)*h;
        Palette palette;
        const int method=palette.collect(rgb,n)?2:choose(rgb,n);
        // Avoid extra warm-up tables for tiny images. The band count is
        // recorded so a decoder can use a different number of workers.
        const int budget=method==2?4:method==1?12:16;
        const int bands=std::min({h,budget,int(1+n/80000)});
        std::vector<Encoder> result(bands);
        if(!parallel(threads,bands,[&](int i) {
            auto& io=result[i];
            io.bytes.reserve(n/bands*5/4+32);
            band(io,palette,method,w,h,i,bands,rgb,nullptr);
            io.finish();
        })) return 2;
        const size_t overhead=turHeader+bands*4+3*palette.count;
        size_t len=overhead;
        for(auto& io:result) len+=io.bytes.size();
        auto* data=static_cast<uint8_t*>(std::malloc(len));
        if(!data) return 2;
        std::memcpy(data,"TUR1",4);
        put32(data+4,unsigned(mode));
        put32(data+8,unsigned(w));
        put32(data+12,unsigned(h));
        data[16]=uint8_t(method); data[17]=uint8_t(bands);
        data[18]=uint8_t(palette.count); data[19]=uint8_t(palette.count>>8);
        for(int i=0;i<palette.count;++i)
            for(int j=0;j<3;++j) data[turHeader+4*bands+3*i+j]=uint8_t(palette.rgb[i]>>(8*j));
        size_t offset=overhead;
        for(int i=0;i<bands;++i) {
            const auto& b=result[i].bytes;
            put32(data+turHeader+4*i,uint32_t(b.size()));
            std::memcpy(data+offset,b.data(),b.size());
            offset+=b.size();
        }
        *out=data;*size=len;
        return 0;
    } catch(...) { return 2; }
}
namespace {
bool validHeader(const char* tag,int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    return src && rgb && valid(w,h) && threads>=1 && threads<=8 && size>=turHeader &&
        !std::memcmp(src,tag,4) && !get32(src+4) && get32(src+8)==unsigned(w) && get32(src+12)==unsigned(h);
}
// The caller validated the common 16-byte prefix, which may belong to
// another codec. Offsets below are relative to the original stream.
int turboPayload(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(size<turHeader || src[16]>2) return 1;
    const int bands=src[17];
    if(bands<1 || bands>maxBands || bands>h || size<turHeader+4*bands) return 1;
    std::array<size_t,maxBands+1> offsets{};
    Palette palette;
    palette.count=int(src[18])+256*src[19];
    offsets[0]=turHeader+4*bands+3*palette.count;
    if(offsets[0]>size || palette.count>256 || (palette.count>0)!=(src[16]==2)) return 1;
    for(int i=0;i<palette.count;++i)
        palette.rgb[i]=Palette::get(src+turHeader+4*bands+3*i);
    for(int i=0;i<bands;++i) {
        const size_t bytes=get32(src+turHeader+i*4);
        if(bytes<5 || bytes>size-offsets[i] || src[offsets[i]]!=0) return 1;
        offsets[i+1]=offsets[i]+bytes;
    }
    if(offsets[bands]!=size) return 1;
    return parallel(threads,bands,[&](int i) {
        Decoder io(src+offsets[i],offsets[i+1]-offsets[i]);
        band(io,palette,src[16],w,h,i,bands,nullptr,rgb);
        if(io.p!=io.end || io.value!=0) throw 1;
    }) ? 0 : 3;
}
}
extern "C" int tur_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!validHeader("TUR1",threads,src,size,w,h,rgb))return 1;
    return turboPayload(threads,src,size,w,h,rgb);
}
extern "C" void tur_free(uint8_t* p){std::free(p);}
