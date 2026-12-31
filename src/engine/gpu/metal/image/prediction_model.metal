// GSC1 predictive RGB(A). A SIMD group visits diagonals x + 2*y in an independent
// rectangle. Left, up, upper-left and upper-right are all earlier diagonals.
// The decoder obtains those samples from registers, never from another threadgroup.
namespace gsc_pred {
using B = uchar;
using Record = ulong;
using H = ushort;
constant constexpr U all = 0xffffffffu;
using gsc_layout::medWidth;
using gsc_layout::fitWidth;
constant constexpr U height = gsc_layout::rows;
constexpr U pitch(U width) { return width * height * 4 + 4; }
using gsc_layout::models;
using gsc_layout::alphabet;
using gsc_layout::precision;
constant constexpr U scale = 1 << precision;
constant constexpr U chromaOffset = gsc_layout::greenContexts - 20;
// The 16-bit renormalization word covers one entire token and its raw
// suffix. Require enough frequency for rare tokens with >4 suffix bits.
constant constexpr U lower = 1 << 16;

struct Tile {
    U x, y, w, h;
    inline Tile(U gid,U W, U Ht, U width) {
        U nx = (W + width - 1) / width;
        x = (gid % nx) * width;
        y = (gid / nx) * height;
        w = min(width, W - x);
        h = min(height, Ht - y);
    }
    inline U steps() const { return w + (h - 1) * 2; }
    inline U activeStart(U t) const { return t < w ? 0 : (t - w + 2) / 2; }
    inline U activeEnd(U t) const { return min(h, t / 2 + 1); }
};

inline U loadPixel(device const B* p, U c) {
    return U(p[1]) | (U(p[0]) << 8) | (U(p[2]) << 16) | (c == 4 ? (U(p[3]) << 24) : 0);
}
inline void storePixel(device B* p, U c, U v) {
    p[1] = B(v);
    p[0] = B(v >> 8);
    p[2] = B(v >> 16);
    if (c == 4) p[3] = B(v >> 24);
}
struct History {
    U a=0,b=0,c=0,d=0;
    U ea=0,eb=0,ec=0;
    inline Neighbors neighbors(U x,U y,U w) const {
        U t=simd_shuffle_up(b,1),ul=simd_shuffle_up(c,1);
        U ur=simd_shuffle_up(a,1),tt=simd_shuffle_up(d,2);
        U et=simd_shuffle_up(eb,1),ed=simd_shuffle_up(ec,1),er=simd_shuffle_up(ea,1);
        return {x?a:0, y?t:0, x&&y?ul:0, y&&x+1<w?ur:0, x>1?b:0, y>1?tt:0,
                x?ea:0, y?et:0, x&&y?ed:0, y&&x+1<w?er:0};
    }
    inline void push(U v,U e) {
        d=c; c=b; b=a; a=v;
        ec=eb; eb=ea; ea=e;
    }
};
inline void count(device U* hist,U context,U tok,bool live) {
    const U key=context*alphabet+tok;
    if (live) addWord(hist+key,1u);
}

// One aligned 64-bit record per pixel in raster order. Green uses 9 value
// bits and 7 context bits. R, B and alpha use 8+8 bits. Skipped components
// never update the rANS state.
struct gsc_analyzeArgs {
    device const B* src;
    alignas(8) U W;
    alignas(8) U Ht;
    alignas(8) U channels;
    device Record* records;
    device U* hist;
};
GSC_KERNEL(gsc_analyze) {
    auto [src, W, Ht, channels, records, hist] = args;
    const U lane=tid;
    Tile tile(gid,W,Ht,medWidth);
    hist+=(gid&(gsc_metal::histogramCopies-1))*models*alphabet;
    History history;
    for (U t=0;t<tile.steps();++t) {
        U first=tile.activeStart(t),end=tile.activeEnd(t),x=t-2*lane;
        bool live=lane>=first && lane<end;
        const U pixel=live?loadPixel(src+((tile.y+lane)*W+tile.x+x)*channels,channels):0;
        const Neighbors nb=history.neighbors(x,lane,tile.w);
        U errors=0,cross=0,labels=0,deltas=0;
        #pragma unroll
        for (U k=0;k<4;++k) {
            if (k>=channels) break;
            const Prediction pr=nb.predict(k,pixel,cross);
            const int v=channel(pixel,k);
            const U z=fold(v,pr.p), mag=abs(v-pr.p);
            const U context=k?pr.context+chromaOffset:greenContext(nb.base(),pr);
            labels|=context<<(8*k);
            deltas|=z<<(8*k);
            errors|=mag<<(8*k);
            if (k<2) cross+=mag*(k+1);
        }
        const U code=greenCode(nb,pixel,errors,deltas&255);
        const U context=labels&255;
        count(hist,context,greenToken(code),live);
        Record packed=(context<<9)|code;
        #pragma unroll
        for (U k=1;k<4;++k) {
            if (k>=channels) break;
            const U z=(deltas>>(8*k))&255;
            const U c=(labels>>(8*k))&255;
            count(hist,c,token(z),live && code<copyFirst);
            packed|=Record(code<copyFirst?(c<<8)|z:skip)<<(16*k);
        }
        if (live) records[(tile.y+lane)*W+tile.x+x]=packed;
        history.push(pixel,live?errors:0);
    }
}

inline U scan(U v) {
    for (U d=1;d<32;d*=2) {
        U y=simd_shuffle_up(v,d);
        if (laneId()>=d) v+=y;
    }
    return v;
}
inline U last(U x) { return simd_shuffle(x,31); }

// Normalize each image-wide histogram. Occupied tokens get at least one
// count. The rest are apportioned by cumulative mass with integer rounding.
struct gsc_modelArgs {
    device U* hist;
    device H* model;
};
GSC_KERNEL(gsc_model) {
    auto [hist, model] = args;
    U m=gid,k=tid, id=m*alphabet+k;
    U count=0;
    if (k<alphabet) {
        #pragma unroll
        for (U shard=0; shard<gsc_metal::histogramCopies; ++shard)
            count+=hist[shard*models*alphabet+id];
    }
    U sum=scan(count), n=last(sum);
    if (!n && !k) count=1;
    U active=scan(count ? minimum(m,k) : 0), weight=count>n/scale ? count-n/scale : 0;
    U cumulative=scan(weight), total=last(cumulative);
    if (!total) {
        cumulative=scan(count);
        total=last(cumulative);
    }
    U top=active+U((static_cast<ulong>(cumulative)*(scale-last(active))+total/2)/total);
    U lo=simd_shuffle_up(top,1);
    if (!k) lo=0;
    // The renormalization threshold must be a whole number of 16-bit
    // units. Round rare-token ranges up to that quantum and debit the
    // largest range. Its size is at least ceil(4096/18).
    U quantum=minimum(m,k);
    U f=(top-lo+quantum-1)&~(quantum-1);
    U winner=(f<<5)|k;
    for (U d=16;d;d/=2) winner=max(winner,simd_shuffle_xor(winner,d));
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

struct gsc_lookupArgs {
    device const H* model;
    device U* lookup;
    device U* error;
};
GSC_KERNEL(gsc_lookup) {
    auto [model, lookup, error] = args;
    U m=gid,k=tid;
    if (simd_shuffle(k?0u:addWord(error,0u),0)) return;
    U count=k<alphabet ? model[m*alphabet+k] : 0;
    U sum=scan(count);
    if (simd_any(count&(minimum(m,k)-1)) || last(sum)!=scale) {
        if (!k) setBits(error,8u);
        return;
    }
    // Most 32-slot buckets map to one symbol. A boundary bucket uses
    // a short subtable addressed by the symbol containing its first slot.
    // Different symbols fill disjoint spans, with no per-slot atomics.
    constexpr U width=gsc_metal::lookupWidth, coarse=scale/width;
    const U lo=sum-count,first=(lo+width-1)/width;
    const U owners=ballot(first*width<sum);
    if (!count) return;
    const U entry=(count<<17)|(lo<<5)|k;
    for (U i=first;i<sum/width;++i) lookup[m*coarse+i]=entry;
    const U head=lo&(width-1);
    if (head) {
        // A partial head always has a previous nonempty owner.
        const U owner=31u-clz(owners&((1u<<k)-1));
        U offset=models*coarse+(m*alphabet+owner)*width;
        for (U i=head;i<min(width,head+count);++i) lookup[offset+i]=entry;
    }
    const U tail=sum&(width-1);
    if (tail && first<=sum/width) {
        U offset=models*coarse+(m*alphabet+k)*width;
        lookup[m*coarse+sum/width]=0x80000000|offset;
        for(U i=0;i<tail;++i)lookup[offset+i]=entry;
    }
}
inline U pick(device const U* lookup,U m,U r) {
    constexpr U width=gsc_metal::lookupWidth, coarse=scale/width;
    const U entry=lookup[m*coarse+r/width];
    return (entry>>31)?lookup[(entry&0x7fffffff)+(r&(width-1))]:entry;
}

inline U read16(device const B* p) { return as_type<ushort>(*reinterpret_cast<device const packed_uchar2*>(p)); }
inline U read32(device const B* p) { return as_type<uint>(*reinterpret_cast<device const packed_uchar4*>(p)); }
inline void put16(device B* p,U x) { *reinterpret_cast<device packed_uchar2*>(p)=as_type<packed_uchar2>(ushort(x)); }
inline void put32(device B* p,U x) { *reinterpret_cast<device packed_uchar4*>(p)=as_type<packed_uchar4>(x); }
inline U rank(U votes, U lane) { return popcount(votes & ((1u<<lane)-1)); }
} // namespace gsc_pred
