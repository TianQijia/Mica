#pragma once
// Shared causal guide and residual coder for CHR1 and QCH1.
#include "range.hpp"
#include <cmath>
#include <memory>
// Numerical model and bitstream require IEEE binary64 round-to-nearest.
// Never enable relaxed floating-point optimizations on this translation unit.
#if defined(__FAST_MATH__)
#error "CHR1 cannot use fast-math"
#endif
#ifdef __clang__
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize ("fp-contract=off")
#endif

namespace shcodec {
struct Local {
    double mean, fit, near, agree;
};
// Fit the current chroma against the already known channels over a
// spatially and chromatically weighted causal window. The intercept gives
// the chroma correction at the new pixel. The ridge stabilizes flat regions.
inline Local guide(const int16_t* a,const int16_t* g,const int16_t* r,int d,int med,int rad,int span) {
    double sw=0,sx=0,sy=0,sz=0,sxx=0,sxy=0,syy=0,sxz=0,syz=0;
    double nearest=0,nw=0;
    for(int dy=-rad;dy<=0; ++dy)
        for(int dx=-rad;dx<=(dy==0?-1:rad); ++dx) {
            const int j=dy*d+dx;
            const double x=g[j]-g[0], y=r[j]-r[0], z=a[j]-med;
            const double dist=dx*dx+dy*dy;
            const double w=1./(dist*(span+x*x+y*y));
            const double k=w*w;
            sw+=w; sx+=w*x; sy+=w*y; sz+=w*z;
            sxx+=w*x*x; sxy+=w*x*y; syy+=w*y*y;
            sxz+=w*x*z; syz+=w*y*z;
            nearest+=k*z; nw+=k;
        }
    double rx=sxz-sx*sz/sw,ry=syz-sy*sz/sw;
    double xx=sxx-sx*sx/sw+0.055,xy=sxy-sx*sy/sw,yy=syy-sy*sy/sw+0.055;
    const double u=(rx*yy-ry*xy)/(xx*yy-xy*xy), v=(ry*xx-rx*xy)/(xx*yy-xy*xy);
    return {sz/sw,(sz-u*sx-v*sy)/sw,nearest/nw,(sz-rx*sx/xx)/sw};
}

// Independently adapt magnitude and polarity probabilities to activity,
// clipping, channel error and the fractional part of the prediction.
struct Coder {
    Distribution magnitude[5][6][32];
    Frequency sign[9][11][8][4];
    template<class IO> int transfer(IO& io,int actual,int q,int base,int err,int activity,bool flatzone){
        const int p=std::clamp((q+512)/1024,0,255);
        const int cross=std::abs(err);
        const int level=cross==0?0:cross<3?1:cross<8?2:cross<24?3:4;
        const int frac=q-p*1024;
        const int bits=std::min(31,bucket(activity));
        const int ctx=(p==255||p==0?1:flatzone?2:0)+3*(std::abs(frac)>200&&bits<10);
        const int mag=magnitude[level][ctx][bits].code(io,std::abs(actual-p));
        if(!mag)return p;
        if(mag>std::min(p,255-p)){
            const int v=p<128?p+mag:p-mag;
            if(unsigned(v)>255)throw 1;
            return v;
        }
        const int sc=(err>0?1:err<0?2:0)+3*(base>p?1:base<p?2:0);
        return p+(io.bit(sign[sc][bits/3][(frac+512)>>7][std::min(4,mag)-1],actual<p)?-mag:mag);
    }
};
inline int median3(int w,int n,int d){
    return std::clamp(w+n-d,std::min(w,n),std::max(w,n));
}
} // namespace shcodec
