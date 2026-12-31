// Adaptive predictive RGB codec. No pretrained parameters or external libraries.
#include <algorithm>
#include <cstdint>
#include "../../common/image_limits.hpp"
#include <cstdlib>
#include <cstring>
#include <vector>
#include <array>

namespace {
using std::uint8_t;
using std::uint32_t;
using std::uint64_t;
using std::size_t;

constexpr uint32_t renorm = 1u << 24;
constexpr size_t header = 16;

static void put32(uint8_t* b, uint32_t v) {
    for (int i=0; i<4; ++i) b[i]=uint8_t(v >> (i*8));
}
static uint32_t get32(const uint8_t* b) {
    return b[0] | (uint32_t(b[1])<<8) | (uint32_t(b[2])<<16) | (uint32_t(b[3])<<24);
}

// A reciprocal table avoids an integer division in every binary decision.
// Multiplication is rounded down identically at both ends of the stream.
constexpr auto inverses=[] {
    std::array<uint32_t,1024> inv{};
    for(unsigned i=2;i<1024;i++) inv[i]=uint32_t((uint64_t(1)<<32)/i);
    return inv;
}();
struct Frequency {
    uint16_t zero=1, total=2;
    inline uint32_t split(uint32_t range) const {
        return uint32_t((uint64_t(range)*inverses[total])>>32)*zero;
    }
    inline void observe(unsigned one) {
        total += 2;
        zero += (one ^ 1u) * 2;
        if (total >= 1024) {
            zero = (zero + 1) >> 1;
            total = (total >> 1) + 1;
        }
    }
};

// Byte-oriented range coder. Delay 0xff bytes until a carry is resolved.
struct Encoder {
    static constexpr bool writing=true;
    std::vector<uint8_t> bytes;
    uint64_t low=0;
    uint32_t range=~0u;
    uint8_t cached=0;
    size_t pending=1;
    void shift() {
        const unsigned carry=unsigned(low >> 32);
        if (uint32_t(low)<0xff000000u || carry) {
            bytes.push_back(uint8_t(cached+carry));
            if (pending>1) bytes.insert(bytes.end(),pending-1,uint8_t(255+carry));
            cached=uint8_t(low >> 24);
            pending=1;
        } else ++pending;
        low=uint32_t(low)<<8;
    }
    inline unsigned bit(Frequency& model, unsigned one) {
        const uint32_t split=model.split(range);
        if (one) {low+=split; range-=split;}
        else range=split;
        model.observe(one);
        while (range<renorm) {range<<=8; shift();}
        return one;
    }
    void finish() { for (int i=0;i<5;++i) shift(); }
};
struct Decoder {
    static constexpr bool writing=false;
    const uint8_t *p,*end;
    uint32_t value=0, range=~0u;
    Decoder(const uint8_t *src,size_t n):p(src),end(src+n) {
        for(int i=0; i<5; ++i) value=(value<<8)|*p++;
    }
    inline unsigned bit(Frequency& model, unsigned) {
        const uint32_t split=model.split(range);
        const unsigned one=value>=split;
        if (one) {value-=split; range-=split;}
        else range=split;
        model.observe(one);
        while (range<renorm) {
            if(p==end) throw 1;
            range<<=8;
            value=(value<<8)|*p++;
        }
        return one;
    }
};

struct Distribution {
    Frequency prefix[8], tail[8][8];
    template<class IO>
    inline unsigned code(IO& io, unsigned rank) {
        unsigned n=0;
        ++rank;
        while(n<8 && io.bit(prefix[n],rank>=(2u<<n))) ++n;
        if (n==8) return 255;
        unsigned v=1;
        for(int b=int(n)-1; b>=0; --b)
            v=v*2+io.bit(tail[n][b],(rank>>b)&1);
        return v-1;
    }
};

struct Pixel {
    int16_t sample[3]={}, error[3]={};
};
struct Expert {
    static constexpr int K=16, scale=1024;
    int16_t weight[K]={};
    inline int infer(int base, const int* f) const {
        int y=base*scale;
        for (int j=0;j<K;++j) y+=weight[j]*f[j];
        return y;
    }
    // Normalized online gradient descent. Bound the influence of a single outlier.
    inline void learn(int error,const int* f) {
        int norm=64;
        for(int j=0;j<K;++j) norm+=f[j]*f[j];
        const int step=std::clamp(error,-24*scale,24*scale)*96/norm;
        for (int j=0;j<K;++j)
            weight[j]=int16_t(std::clamp(weight[j]+step*f[j]/1024,-1536,1536));
    }
};
inline int bucket(int x) {
    // Two bins per octave. All indices remain within 32 columns.
    const unsigned u=unsigned(x)+1;
#if defined(__GNUC__) || defined(__clang__)
    const int k=31-__builtin_clz(u);
#else
    int k=0;
    for (unsigned v=u; v>1; v>>=1) ++k;
#endif
    return 2*k+(k ? int((u>>(k-1))&1) : 0);
}
struct Channel {
    Expert models[8][48];
    Distribution probs[5][6][32];
    Frequency sign[9][11][8][4];
};

template<class IO>
void run(IO& io, int width,int height,const uint8_t* src,uint8_t* dst) {
    std::vector<Channel> model(3);
    const int stride=width+4;
    std::vector<Pixel> mem(size_t(stride)*3);
    const int order[3]={1,0,2};
    for (int y=0;y<height;++y) {
        Pixel* line=mem.data()+(y%3)*stride+2;
        Pixel* prev=mem.data()+((y+2)%3)*stride+2;
        Pixel* prev2=mem.data()+((y+1)%3)*stride+2;
        for(int x=0;x<width;++x) {
            Pixel& now=line[x];
            const Pixel &w=line[x-1], &n=prev[x], &nw=prev[x-1], &ne=prev[x+1];
            const size_t pos=(size_t(y)*width+x)*3;
            for(int c=0;c<3;++c) {
                // The first plane is green. The next planes store R-G and B-G.
                const int bias=c ? now.sample[0] : 0;
                const int l=w.sample[c], t=n.sample[c], d=nw.sample[c], r=ne.sample[c];
                const int med=std::clamp(l+t-d,std::min(l,t),std::max(l,t));
                const int ax=std::abs(t-d)+std::abs(l-line[x-2].sample[c]);
                const int ay=std::abs(l-d)+std::abs(t-prev2[x].sample[c]);
                const int rough=ax+ay;
                const int shape=ax>2*ay ? 0 : ay>2*ax ? 1 : ((l-d)*(t-d)>0 ? 2 : 3);
                const int el=w.error[c], et=n.error[c], eg=c ? now.error[0] : 0;
                const int a1=l-line[x-2].sample[c], a2=t-prev2[x].sample[c];
                const int a3=t-prev2[x-1].sample[c], a4=t-prev2[x+1].sample[c];
                // The learner sees only decoded samples and past errors.
                const int features[16]={
                    l-med,t-med,r-med,a1,a2,el+et,eg,c==2?now.error[1]:r-t,
                    d-med,el-et,nw.error[c],ne.error[c],a3,a4,
                    prev[x-2].sample[c]-d,prev[x+2].sample[c]-r
                };
                // Pick a local expert before observing this symbol.
                const int texture=rough>100?3:rough>40?2:rough>8?1:0;
                const int cross0=std::abs(eg), colorclass=cross0>6;
                const int clip=(med+bias>=250 || med+bias<=5);
                const int mid=(l==med?1:t==med?2:0);
                const int group=texture+4*(mid+3*colorclass+6*clip);
                Expert& expert=model[c].models[shape+(rough>24 ? 4 : 0)][group];
                const int pred=expert.infer(med+bias,features);
                const int p=std::clamp((pred+512)/1024,0,255);
                const int activity=(std::abs(el)+std::abs(et))*4+
                    2*(std::abs(nw.error[c])+std::abs(ne.error[c]))+rough;
                const int level=cross0==0 ? 0 : cross0<3 ? 1 : cross0<8 ? 2 : cross0<24 ? 3 : 4;
                const int boundary=(p==255 || p==0) ? 1 : (std::abs(l-t)+std::abs(d-t)==0) ? 2 : 0;
                const int frac=pred-p*1024;
                const int bits=bucket(activity);
                const int nearest=std::min(p,255-p);
                const int ctx=boundary+3*(std::abs(frac)>200 && bits<10);
                auto& dist=model[c].probs[level][ctx][bits];
                int real=0;
                if constexpr(IO::writing) real=src[pos+order[c]];
                const unsigned mag=dist.code(io, unsigned(std::abs(real-p)));
                if(!mag) real=p;
                // Beyond the nearer endpoint there is only one legal sign.
                else if (mag>unsigned(nearest)) {
                    real=p<128?p+int(mag):p-int(mag);
                    if(unsigned(real)>255u) throw 1;
                } else {
                    // Residual polarity often follows either the green-channel error or
                    // the direction of the learned correction at small magnitudes.
                    const int sc=(eg>0 ? 1 : eg<0 ? 2 : 0)+3*(med+bias>p ? 1 : med+bias<p ? 2 : 0);
                    auto& sign=model[c].sign[sc][bits/3][(frac+512)>>7][std::min(4u,mag)-1];
                    real=p+(io.bit(sign,real<p)?-int(mag):int(mag));
                }
                if constexpr(!IO::writing) dst[pos+order[c]]=uint8_t(real);
                now.sample[c]=int16_t(real-bias);
                now.error[c]=int16_t(real-p);
                expert.learn(real*1024-pred,features);
            }
        }
    }
}

bool valid(int w,int h) {
    return w>0 && h>0 && shlimit::dimensions(w,h);
}
} // namespace

extern "C" int ada_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    (void)threads;
    if(!out || !size) return 1;
    *out=nullptr; *size=0;
    if(!rgb || !valid(w,h) || mode!=0) return 1;
    try {
        Encoder io;
        io.bytes.reserve(size_t(w)*h*5/4+header);
        io.bytes.resize(header);
        std::memcpy(io.bytes.data(),"ADA2",4);
        put32(io.bytes.data()+4,unsigned(mode));
        put32(io.bytes.data()+8,unsigned(w));
        put32(io.bytes.data()+12,unsigned(h));
        run(io,w,h,rgb,nullptr);
        io.finish();
        auto *result=static_cast<uint8_t*>(std::malloc(io.bytes.size()));
        if(!result) return 2;
        std::memcpy(result,io.bytes.data(),io.bytes.size());
        *out=result; *size=io.bytes.size();
        return 0;
    } catch (...) {return 2;}
}
extern "C" int ada_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    (void)threads;
    if(!src || !rgb || !valid(w,h) || size<header+5 || std::memcmp(src,"ADA2",4) ||
       get32(src+4)!=0 || get32(src+8)!=unsigned(w) || get32(src+12)!=unsigned(h) || src[header]!=0) return 1;
    try {
        Decoder io(src+header,size-header);
        run(io,w,h,nullptr,rgb);
        return io.p==io.end && io.value==0 ? 0 : 3;
    } catch (...) {return 3;}
}
extern "C" void ada_free(uint8_t* p) {std::free(p);}
