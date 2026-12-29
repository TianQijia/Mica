// PRI1: choose a reversible predictor separately for each independent strip.
// Each arithmetic stream has an unused leading zero byte. Store the selected
// method there. The unsigned decoder shifts this byte out during initialization.
#define tur_private_ada_encode pri_ada_encode
#define tur_private_ada_decode pri_ada_decode
#define tur_private_ada_free pri_ada_free
#define tur_private_den_encode pri_den_encode
#define tur_private_den_decode pri_den_decode
#define tur_private_den_free pri_den_free
#define tur_encode pri_tur_encode
#define tur_decode pri_tur_decode
#define tur_free pri_tur_free
#include "turbo.cpp"
#undef tur_encode
#undef tur_decode
#undef tur_free
#undef tur_private_ada_encode
#undef tur_private_ada_decode
#undef tur_private_ada_free
#undef tur_private_den_encode
#undef tur_private_den_decode
#undef tur_private_den_free

namespace {
struct PrismModel {
    Predictor fit[64]; Frequency same[8][8];
    Distribution mag[4][3][27];
    Frequency sign[5][7][6][3];
};

template<int C,class IO>
void guided(IO& io,int w,int h,const uint8_t* src,uint8_t* dst,int16_t* green,
           int16_t* red,int16_t* values,int16_t* errors,int variant) {
    auto model=std::make_unique<PrismModel>();
    PrismModel& m=*model;
    const int order[]={variant==3?0:1,variant==3?1:0,2};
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
            const int base=C?g[0]+med:med; int local=0;
            // Each decoded plane is a guide to the geometry of the next.
            if constexpr(C>0){
                const int taps[6]={-1,-d,-d-1,-d+1,-2,-2*d};
                int W=0,X=0,S=0,XX=0,XS=0;
                for(int j=0;j<6;j++){
                    const int k=taps[j], x0=g[k]-g[0], x1=C==2?r[k]-r[0]:0;
                    int wt=(128>>(j/2))*32/(16+x0*x0+x1*x1)+1;
                    int v=a[k]-med;
                    W+=wt; X+=wt*x0; S+=wt*v;
                    XX+=wt*x0*x0;XS+=wt*x0*v;
                }
                const int v=XX+128;
                const int64_t den=int64_t(W)*v-int64_t(X)*X;
                int estimate=int((int64_t(S)*v-int64_t(X)*XS)/den);
                local=std::clamp(estimate,-64,64);
            }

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
                C?local:ul-a[-d-2],C?eg:ur-a[-d+2],
                C==2?r[0]-r[-1]:C?g[0]-g[1]:e[-2],
                C==2?r[0]-r[-d]:C?g[0]-g[d]:e[-2*d]};
            const int delta=expert.predict(f);
            const int p=std::clamp(base+((delta+512)>>10),0,255);
            int value=0;
            if constexpr(IO::writing) value=src[pos];
            const int level=bucket(energy+std::abs(base-p)*4);
            if constexpr(C!=0){
                if(variant==2 && (g[0]==g[-1] || g[0]==g[-d])){
                    int q=g[0]+(g[0]==g[-1]?l:t);
                    if(q>=0&&q<256&&io.bit(m.same[(g[0]==g[-1])+2*(g[0]==g[-d])+4*(l==t)][std::min(7,level/3)],value==q)){
                        if constexpr(!IO::writing) dst[pos]=uint8_t(q);
                        a[0]=q-g[0];e[0]=q-p;
                        expert.fit((q-base)*1024-delta,f);
                        continue;
                    }
                }
            }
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
void striped(IO& io,int w,int h,const uint8_t* src,uint8_t* dst,int variant) {
    const size_t n=size_t(w+4)*(h+4);
    std::vector<int16_t> memory(n*4);
    auto *g=memory.data(),*r=g+n,*b=r+n,*e=b+n;
    // Green leads in variants 1 and 2. Red leads in variant 3.
    guided<0>(io,w,h,src,dst,g,r,g,e,variant);
    guided<1>(io,w,h,src,dst,g,r,r,e,variant);
    guided<2>(io,w,h,src,dst,g,r,b,e,variant);
}


template<class IO>
void apply(IO& io,const Palette& palette,int method,int w,int h,int idx,int count,const uint8_t* src,uint8_t* dst,int variant) {
    if(variant==0){band(io,palette,method,w,h,idx,count,src,dst);return;}
    const int y=idx*h/count, rows=(idx+1)*h/count-y;
    const size_t offset=size_t(w)*y*3;
    if constexpr(IO::writing) src+=offset; else dst+=offset;
    striped(io,w,rows,src,dst,variant);
}
}
extern "C" int pri_encode(int mode,int threads,int w,int h,const uint8_t* rgb,uint8_t** out,size_t* size) {
    if(!out || !size) return 1;
    *out=nullptr; *size=0;
    if(!rgb || !valid(w,h) || mode!=0 || threads<1 || threads>8) return 1;
    try {
        const size_t n=size_t(w)*h;
        Palette palette;
        const int method=palette.collect(rgb,n)?2:choose(rgb,n);
        // Avoid extra warm-up tables for tiny images. The band count is
        // recorded so a decoder can use a different number of workers.
        const int budget=method==2?4:method==1?12:8;
        const int bands=std::min({h,budget,int(n<240000?1:n<700000?3:n<1050000?4:8)});
        std::vector<Encoder> result(bands);
        if(!parallel(threads,bands,[&](int i) {
            // Choose on completed bitstreams, including all coder flush bytes.
            for(int pass=0;pass<(method==0 ? 4:1);++pass) {
                Encoder io;
                io.bytes.reserve(n/bands*5/4+32);
                apply(io,palette,method,w,h,i,bands,rgb,nullptr,pass);
                io.finish();
                if(io.bytes[0]) throw 1;
                io.bytes[0]=uint8_t(pass);
                if(pass==0||io.bytes.size()<result[i].bytes.size())result[i]=std::move(io);
            }
        })) return 2;
        const size_t overhead=turHeader+bands*4+3*palette.count;
        size_t len=overhead;
        for(auto& io:result) len+=io.bytes.size();
        auto* data=static_cast<uint8_t*>(std::malloc(len));
        if(!data) return 2;
        std::memcpy(data,"PRI1",4);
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
extern "C" int pri_decode(int threads,const uint8_t* src,size_t size,int w,int h,uint8_t* rgb) {
    if(!src || !rgb || !valid(w,h) || threads<1 || threads>8 || size<turHeader ||
        std::memcmp(src,"PRI1",4) || get32(src+4)!=0 || get32(src+8)!=unsigned(w) ||
        get32(src+12)!=unsigned(h) || src[16]>2) return 1;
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
        if(bytes<5 || bytes>size-offsets[i] || src[offsets[i]]>(src[16]==0?3:0)) return 1;
        offsets[i+1]=offsets[i]+bytes;
    }
    if(offsets[bands]!=size) return 1;
    return parallel(threads,bands,[&](int i) {
        Decoder io(src+offsets[i],offsets[i+1]-offsets[i]);
        apply(io,palette,src[16],w,h,i,bands,nullptr,rgb,src[offsets[i]]);
        if(io.p!=io.end || io.value!=0) throw 1;
    }) ? 0 : 3;
}
extern "C" void pri_free(uint8_t* p){std::free(p);}
