#pragma once
// The device-side GSC1 contract. The histogram builder and both native
// decoders must agree on every residual, context and predictor feature.
namespace gsc_pred {
using U = unsigned;
GSC_FN U token(U symbol) {
    U log = 31u - gsc_math::leadingZeros(symbol | 8u);
    return symbol < 8 ? symbol : 8 + 2 * (log - 3) + ((symbol >> (log - 1)) & 1);
}
GSC_FN U suffix(U sym) { return sym < 8 ? 0 : (sym - 8) / 2 + 2; }
GSC_FN U minimum(U m,U t) {
    // Green has a distinct alphabet, including seven suffix bits for
    // token 16 and no suffix for the exact-prediction token 17.
    if (m<gsc_layout::greenContexts) return t==14?2u:t==15?4u:t==16?8u:1u;
    return t<16?(t<14?1u:2u):4u;
}
GSC_FN int channel(U v, U k) { return int((v >> (8 * k)) & 255); }
GSC_FN int color(U v, U k) {
    return channel(v, k) - (k == 1 || k == 2 ? int(v & 255) : 0);
}
GSC_FN int clamp8(int n) { return max(0, min(255, n)); }
GSC_FN int median(int l, int t, int ul) {
    return min(max(l,t), max(min(l,t), l+t-ul));
}
struct Prediction { int p; U context; bool reverse = false; };
struct Neighbors {
    U left, above, corner, right, west, north, el, et, ed, er;
    GSC_FN Neighbors base() const {return *this;}
    GSC_FN Prediction predict(U k, U pixel, U cross,
                              GSC_LOCAL const short* = nullptr, bool = false, int = 0) const {
        int l = color(left, k), t = color(above, k), ul = color(corner, k);
        int rough = abs(l-ul) + abs(t-ul) + abs(l-color(west,k)) + abs(t-color(north,k));
        int base = median(l,t,ul);
        bool chroma = k == 1 || k == 2;
        int p = clamp8(base + (chroma ? int(pixel & 255) : 0));
        U energy = rough + 4 * (channel(el,k)+channel(et,k)) + 2 * (channel(ed,k)+channel(er,k));
        U level = min(9u, 31u - gsc_math::leadingZeros(energy + 1));
        U border = p == 0 || p == 255;
        U bin = chroma ? (k == 1 ? 1 : 4) + (cross > 0) + (cross > 6) : (k == 3 ? 7 : 0);
        return {p, level + 10 * (border + 2 * bin)};
    }
};
GSC_FN U fold(int v,int p) {
    int d = v-p, m = abs(d), edge = min(p,255-p);
    return m > edge ? edge + m : 2*m - (d < 0);
}
GSC_FN int unfold(U symbol,int p) {
    int edge = min(p,255-p);
    if (symbol > U(2 * edge)) return p < 128 ? int(symbol) : 255 - int(symbol);
    return p + ((symbol & 1) ? -int((symbol + 1) / 2) : int(symbol / 2));
}

GSC_CONST U skip=0xffffu;
GSC_CONST U copyFirst=256, exact=260;

GSC_FN U copyGroup(Neighbors n) {
    // Repeated neighbors predict the direction of the next color copy.
    const bool leftRun=n.left==n.west, upRun=n.above==n.right;
    const bool leftCorner=n.left==n.corner, upCorner=n.above==n.corner;
    if (n.left==n.above) return (leftCorner?0u:1u)+2u*upRun;
    if (leftCorner) return 4u+upRun;
    if (upCorner) return 6u+leftRun;
    return upRun?9u:leftRun?10u:8u;
}
GSC_FN U greenContext(Neighbors n,Prediction green) {
    return copyGroup(n)*10+(green.context%10);
}
GSC_FN U greenCode(Neighbors n,U pixel,U errors,U z) {
    return pixel==n.left?256u:pixel==n.above?257u:pixel==n.corner?258u:
           pixel==n.right?259u:!errors?exact:z;
}
GSC_FN U greenToken(U code) {
    if (code>=copyFirst) return code==exact?17u:code-copyFirst;
    return code<8?4u+code:9u+(31u-gsc_math::leadingZeros(code));
}
GSC_FN U greenBits(U tok) {
    return tok>=12 && tok<=16 ? tok-9 : 0;
}
GSC_FN U reference(Neighbors n,U label) {
    return label==0?n.left:label==1?n.above:label==2?n.corner:n.right;
}
} // namespace gsc_pred

namespace gsc_fit {
using namespace gsc_pred;
// Quantized predictors. The fit is image-local. Decoding uses signed integer
// dot products only, so reconstruction is independent of the decoding
// GPU's floating-point behavior. All operands are causal with respect to x+2y.
GSC_CONST U taps=gsc_layout::taps, groups=gsc_layout::groups, axes=gsc_layout::channels;
GSC_CONST U coeffs=taps*groups*axes;

#ifdef __METAL_VERSION__
// The feature weight is one for every delta >= 91. Generate the exact
// integer weights at compile time to remove 8 divisions per pixel.
struct WeightTable { ushort value[92]; };
constexpr WeightTable makeWeights() {
    WeightTable table{};
    for (U d=0; d<92; ++d) table.value[d]=ushort(8192/(d*d+8)+1);
    return table;
}
constant constexpr WeightTable weights = makeWeights();
#endif
struct Features {
    int f[taps];
    U group;
    int baseline;
    U rough;

    template<class Ptr> GSC_FN int sum(Ptr coeff) const {
#ifdef GSC_HOST_SIMD
        return ::mica::gsc::cpu::simd::dot12(f,coeff+group*taps);
#else
        int result=0;
#if defined(__METAL_VERSION__) || defined(__CUDACC__) || defined(__CUDACC_RTC__) || defined(__clang__)
        #pragma unroll
#endif
        for (U j=0;j<taps;++j) result+=f[j]*int(coeff[group*taps+j]);
        return result;
#endif
    }
};
// The fractional prediction and the previous channel's error select the
// more probable sign first. Both are known before reading this residual.
GSC_FN bool reverseSign(U k,int delta,int previous) {
    int fraction=((delta+512)&1023)-512;
    int guide=k==1?-previous:k==2?previous:0;
    return fraction+32*guide<0;
}
struct Neighborhood {
    Neighbors basic;
    GSC_FN Neighbors base() const {return basic;}
    U ttl,ttr,tll,lll,ttt,ttll;
    static GSC_FN int weight(int g,int r,U neighbor,bool blue) {
        int delta=abs(g-channel(neighbor,0))+(blue?abs(r-color(neighbor,1)):0);
#ifdef __METAL_VERSION__
        return weights.value[min(delta,91)];
#else
        return 8192/(delta*delta+8)+1;
#endif
    }
    GSC_FN Features feature(U k, U pixel) const {
        const U left=basic.left, above=basic.above, corner=basic.corner, right=basic.right;
        const U west=basic.west, north=basic.north;
        int l=color(left,k),t=color(above,k),ul=color(corner,k),ur=color(right,k);
        int ll=color(west,k),tt=color(north,k);
        int med=median(l,t,ul);
        U ax=abs(l-ul)+abs(t-tt),ay=abs(t-ul)+abs(l-ll),rough=ax+ay;
        U edge=ax>ay*2?0:ay>ax*2?1:(l-ul)*(t-ul)>0?2:3;
        Features d;
        d.f[0]=l-med;d.f[1]=t-med;d.f[2]=ul-med;d.f[3]=ur-med;
        d.rough=rough;
        if (k==0 || k==3) {
            d.baseline=med;
            d.group=edge+4*((rough>4)+(rough>24)+(rough>80)+4*(med>249 || med<6));
            d.f[4]=l-ll;d.f[5]=t-tt;
            d.f[6]=t-color(ttl,k);d.f[7]=t-color(ttr,k);
            d.f[8]=ul-color(tll,k);d.f[9]=l-color(lll,k);
            d.f[10]=t-color(ttt,k);d.f[11]=ul-color(ttll,k);
        } else {
            int g=channel(pixel,0), r=color(pixel,1);
            int L=channel(left,0),T=channel(above,0),D=channel(corner,0);
            int eg=g-median(L,T,D);
            int base=g+med;
            d.baseline=base;
            d.group=k*groups+edge+4*((rough>15)+2*((base>249 || base<6)+2*(abs(eg)>4)));
            d.f[4]=eg; d.f[5]=clamp8(base)-base;
            d.f[6]=median(L+l,T+t,D+ul)-base;
            int a=weight(g,r,left,k==2), b=weight(g,r,above,k==2);
            int c=weight(g,r,corner,k==2)/2,e=weight(g,r,right,k==2)/2;
            d.f[7]=8*(a*d.f[0]+b*d.f[1]+c*d.f[2]+e*d.f[3])/(a+b+c+e);
            d.f[8]=g-L; d.f[9]=g-T;
            d.f[10]=k==2?r-color(left,1):g-D;
            d.f[11]=k==2?r-color(above,1):g-channel(right,0);
        }
        return d;
    }
    GSC_FN Prediction predict(U k,U pixel,U cross,GSC_LOCAL const short* coeff,bool interior,int previous) const {
        auto f=feature(k,pixel);
        int delta=interior && k<3?f.sum(coeff):0;
        int p=clamp8(f.baseline+((delta+512)>>10));
        U energy=f.rough+4*(channel(basic.el,k)+channel(basic.et,k)+abs(p-f.baseline))+2*(channel(basic.ed,k)+channel(basic.er,k));
        U level=min(9u,31u-gsc_math::leadingZeros(energy+1));
        U border=p==0 || p==255;
        U bin=k==1||k==2?(k==1?1:4)+(cross>0)+(cross>6):(k==3?7:0);
        return {p,level+10*(border+2*bin),reverseSign(k,delta,previous)};
    }
};
} // namespace gsc_fit
