#pragma once
// TUR1 strip processing is also the zero-variant predictor in PRI1.
#include "bands.hpp"
#include "ink.hpp"

namespace shcodec {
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

template<class IO>
void band(IO& io,const Palette& palette,int method,int w,int h,int idx,int count,const uint8_t* src,uint8_t* dst) {
    const int y=idx*h/count,rows=(idx+1)*h/count-y;
    const size_t offset=size_t(w)*y*3;
    if constexpr(IO::writing) src+=offset; else dst+=offset;
    if(method==2) palette.apply(io,w,rows,src,dst);
    else if(method==1) ink(io,w,rows,src,dst);
    else color(io,w,rows,src,dst);
}
} // namespace shcodec
