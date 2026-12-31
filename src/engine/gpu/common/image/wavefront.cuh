#pragma once
// GSC1 predictive RGB(A). A SIMD group visits diagonals x + 2*y in an independent
// rectangle. Left, up, upper-left and upper-right are all earlier diagonals.
// The decoder obtains those samples from registers, never from another threadgroup.
namespace gsc_pred {
using B = unsigned char;
using Record = gsc_math::Wide;
using H = unsigned short;
GSC_CONST U all = 0xffffffffu;
using gsc_layout::medWidth;
using gsc_layout::fitWidth;
GSC_CONST U height = gsc_layout::rows;
GSC_DEVICE constexpr U pitch(U width) { return width * height * 4 + 4; }
using gsc_layout::models;
using gsc_layout::alphabet;
using gsc_layout::precision;
GSC_CONST U scale = 1 << precision;
GSC_CONST U chromaOffset = gsc_layout::greenContexts - 20;
// The 16-bit renormalization word covers one entire token and its raw
// suffix. Require enough frequency for rare tokens with >4 suffix bits.
GSC_CONST U lower = 1 << 16;

struct Tile {
    U x, y, w, h;
    GSC_DEVICE Tile(U gid,U W, U Ht, U width) {
        U nx = (W + width - 1) / width;
        x = (gid % nx) * width;
        y = (gid / nx) * height;
        w = min(width, W - x);
        h = min(height, Ht - y);
    }
    GSC_FN U steps() const { return w + (h - 1) * 2; }
    GSC_FN U activeStart(U t) const { return t < w ? 0 : (t - w + 2) / 2; }
    GSC_FN U activeEnd(U t) const { return min(h, t / 2 + 1); }
};

GSC_FN U loadPixel(GSC_GLOBAL const B* p, U c) {
    return U(p[1]) | (U(p[0]) << 8) | (U(p[2]) << 16) | (c == 4 ? (U(p[3]) << 24) : 0);
}
GSC_FN void storePixel(GSC_GLOBAL B* p, U c, U v) {
    p[1] = B(v);
    p[0] = B(v >> 8);
    p[2] = B(v >> 16);
    if (c == 4) p[3] = B(v >> 24);
}
struct History {
    U a=0,b=0,c=0,d=0;
    U ea=0,eb=0,ec=0;
    GSC_FN Neighbors neighbors(U x,U y,U w) const {
        U t=gsc_math::previous(b,1),ul=gsc_math::previous(c,1);
        U ur=gsc_math::previous(a,1),tt=gsc_math::previous(d,2);
        U et=gsc_math::previous(eb,1),ed=gsc_math::previous(ec,1),er=gsc_math::previous(ea,1);
        return {x?a:0, y?t:0, x&&y?ul:0, y&&x+1<w?ur:0, x>1?b:0, y>1?tt:0,
                x?ea:0, y?et:0, x&&y?ed:0, y&&x+1<w?er:0};
    }
    GSC_FN void push(U v,U e) {
        d=c; c=b; b=a; a=v;
        ec=eb; eb=ea; ea=e;
    }
};
GSC_FN U scan(U v) {
    for (U d=1;d<32;d*=2) {
        U y=gsc_math::previous(v,d);
        if (gsc_math::lane()>=d) v+=y;
    }
    return v;
}
GSC_FN U last(U x) { return gsc_math::broadcast(x,31); }

// Normalize each image-wide histogram. Occupied tokens get at least one
// count. The rest are apportioned by cumulative mass with integer rounding.
GSC_FN void normalize(U m, U k, U count, GSC_GLOBAL U* hist, GSC_GLOBAL H* model) {
    const U id=m*alphabet+k;
    U sum=scan(count), n=last(sum);
    if (!n && !k) count=1;
    U active=scan(count ? minimum(m,k) : 0), weight=count>n/scale ? count-n/scale : 0;
    U cumulative=scan(weight), total=last(cumulative);
    if (!total) {
        cumulative=scan(count);
        total=last(cumulative);
    }
    U top=active+U((static_cast<gsc_math::Wide>(cumulative)*(scale-last(active))+total/2)/total);
    U lo=gsc_math::previous(top,1);
    if (!k) lo=0;
    // The renormalization threshold must be a whole number of 16-bit
    // units. Round rare-token ranges up to that quantum and debit the
    // largest range. Its size is at least ceil(4096/18).
    U quantum=minimum(m,k);
    U f=(top-lo+quantum-1)&~(quantum-1);
    U winner=(f<<5)|k;
    for (U d=16;d;d/=2) winner=max(winner,gsc_math::xorLane(winner,d));
    U excess=last(scan(f))-scale;
    U from=(winner&31);
    if (from>=14) {
        // Debiting the large range in full quanta may require returning
        // a few slots to the zero token.
        U q=minimum(m,from);
        U debit=(excess+q-1)&~(q-1);
        if (!k) f+=debit-excess;
        excess=debit;
    }
    if (k==from) f-=excess;
    lo=scan(f)-f;
    if (k<alphabet) {
        model[id]=H(f);
        hist[id]=(f<<16)|lo;
        hist[id+models*alphabet]=f ? all/f : 0;
    }
}

} // namespace gsc_pred

namespace gsc_fit {
struct FitHistory {
    U a=0,b=0,c=0,d=0,e=0,f=0;
    U ea=0,eb=0,ec=0;
    GSC_FN Neighborhood neighbors(U x,U y,U w) const {
        U t=gsc_math::previous(b,1), ul=gsc_math::previous(c,1);
        U ur=gsc_math::previous(a,1), tt=gsc_math::previous(d,2);
        U et=gsc_math::previous(eb,1), ed=gsc_math::previous(ec,1), er=gsc_math::previous(ea,1);
        U ttl=gsc_math::previous(e,2), ttr=gsc_math::previous(c,2), tll=gsc_math::previous(d,1);
        U ttt=gsc_math::previous(f,3), ttll=gsc_math::previous(f,2);
        return {{x?a:0, y?t:0, x&&y?ul:0, y&&x+1<w?ur:0, x>1?b:0, y>1?tt:0,
                x?ea:0, y?et:0, x&&y?ed:0, y&&x+1<w?er:0},
                y>1&&x?ttl:0, y>1&&x+1<w?ttr:0, x>1&&y?tll:0,
                x>2?c:0, y>2?ttt:0, x>1&&y>1?ttll:0};
    }
    GSC_FN void push(U v,U err) {
        f=e;e=d;d=c;c=b;b=a;a=v;
        ec=eb;eb=ea;ea=err;
    }
};

} // namespace gsc_fit
