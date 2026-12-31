// GSC1 predictive RGB(A). A warp visits diagonals x + 2*y in an independent
// rectangle. Left, up, upper-left and upper-right are all earlier diagonals.
// The decoder obtains those samples from registers, never from another CTA.
#include "frame_layout.cuh"
namespace gsc_pred {
using B = unsigned char;
using Record = unsigned long long;
using H = unsigned short;
using U = unsigned;
constexpr U all = 0xffffffffu;
using gsc_layout::medWidth;
using gsc_layout::fitWidth;
constexpr U height = gsc_layout::rows;
__device__ constexpr U pitch(U width) { return width * height * 4 + 4; }
using gsc_layout::models;
using gsc_layout::alphabet;
using gsc_layout::precision;
constexpr U scale = 1 << precision;
constexpr U chromaOffset = gsc_layout::greenContexts - 20;
// The 16-bit renormalization word covers one entire token and its raw
// suffix. Require enough frequency for rare tokens with >4 suffix bits.
constexpr U lower = 1 << 16;

struct Tile {
    U x, y, w, h;
    __device__ Tile(U W, U Ht, U width) {
        U nx = (W + width - 1) / width;
        x = (blockIdx.x % nx) * width;
        y = (blockIdx.x / nx) * height;
        w = min(width, W - x);
        h = min(height, Ht - y);
    }
    __device__ U steps() const { return w + (h - 1) * 2; }
    __device__ U activeStart(U t) const { return t < w ? 0 : (t - w + 2) / 2; }
    __device__ U activeEnd(U t) const { return min(h, t / 2 + 1); }
};

__device__ __forceinline__ U loadPixel(const B* p, U c) {
    return U(p[1]) | (U(p[0]) << 8) | (U(p[2]) << 16) | (c == 4 ? (U(p[3]) << 24) : 0);
}
__device__ __forceinline__ void storePixel(B* p, U c, U v) {
    p[1] = B(v);
    p[0] = B(v >> 8);
    p[2] = B(v >> 16);
    if (c == 4) p[3] = B(v >> 24);
}
__device__ __forceinline__ U token(U symbol) {
    U log = 31u - __clz(symbol | 8u);
    return symbol < 8 ? symbol : 8 + 2 * (log - 3) + ((symbol >> (log - 1)) & 1);
}
__device__ __forceinline__ U suffix(U sym) { return sym < 8 ? 0 : (sym - 8) / 2 + 2; }
__device__ __forceinline__ U minimum(U m,U t) {
    // Green has a distinct alphabet, including seven suffix bits for
    // token 16 and no suffix for the exact-prediction token 17.
    if (m<gsc_layout::greenContexts) return t==14?2u:t==15?4u:t==16?8u:1u;
    return t<16?(t<14?1u:2u):4u;
}
__device__ __forceinline__ int channel(U v, U k) { return int((v >> (8 * k)) & 255); }
__device__ __forceinline__ int color(U v, U k) {
    return channel(v, k) - (k == 1 || k == 2 ? int(v & 255) : 0);
}
__device__ __forceinline__ int clamp8(int n) { return max(0, min(255, n)); }
__device__ __forceinline__ int median(int l, int t, int ul) {
    return min(max(l,t), max(min(l,t), l+t-ul));
}
struct Prediction { int p; U context; bool reverse = false; };
struct Neighbors {
    U left, above, corner, right, west, north, el, et, ed, er;
    __device__ __forceinline__ Prediction predict(U k, U pixel, U cross,
                                                  const short* = nullptr, bool = false, int = 0) const {
        int l = color(left, k), t = color(above, k), ul = color(corner, k);
        int rough = abs(l-ul) + abs(t-ul) + abs(l-color(west,k)) + abs(t-color(north,k));
        int base = median(l,t,ul);
        bool chroma = k == 1 || k == 2;
        int p = clamp8(base + (chroma ? int(pixel & 255) : 0));
        U energy = rough + 4 * (channel(el,k)+channel(et,k)) + 2 * (channel(ed,k)+channel(er,k));
        U level = min(9u, 31u - __clz(energy + 1));
        U border = p == 0 || p == 255;
        U bin = chroma ? (k == 1 ? 1 : 4) + (cross > 0) + (cross > 6) : (k == 3 ? 7 : 0);
        return {p, level + 10 * (border + 2 * bin)};
    }
};
struct History {
    U a=0,b=0,c=0,d=0;
    U ea=0,eb=0,ec=0;
    __device__ __forceinline__ Neighbors neighbors(U x,U y,U w) const {
        U t=__shfl_up_sync(all,b,1),ul=__shfl_up_sync(all,c,1);
        U ur=__shfl_up_sync(all,a,1),tt=__shfl_up_sync(all,d,2);
        U et=__shfl_up_sync(all,eb,1),ed=__shfl_up_sync(all,ec,1),er=__shfl_up_sync(all,ea,1);
        return {x?a:0, y?t:0, x&&y?ul:0, y&&x+1<w?ur:0, x>1?b:0, y>1?tt:0,
                x?ea:0, y?et:0, x&&y?ed:0, y&&x+1<w?er:0};
    }
    __device__ __forceinline__ void push(U v,U e) {
        d=c; c=b; b=a; a=v;
        ec=eb; eb=ea; ea=e;
    }
};
__device__ __forceinline__ U fold(int v,int p) {
    int d = v-p, m = abs(d), edge = min(p,255-p);
    return m > edge ? edge + m : 2*m - (d < 0);
}
__device__ __forceinline__ int unfold(U symbol,int p) {
    int edge = min(p,255-p);
    if (symbol > U(2 * edge)) return p < 128 ? int(symbol) : 255 - int(symbol);
    return p + ((symbol & 1) ? -int((symbol + 1) / 2) : int(symbol / 2));
}

constexpr U skip=0xffffu;
constexpr U copyFirst=256, exact=260;

__device__ __forceinline__ U copyGroup(const Neighbors& n) {
    // Repeated neighbors predict the direction of the next color copy.
    const bool leftRun=n.left==n.west, upRun=n.above==n.right;
    const bool leftCorner=n.left==n.corner, upCorner=n.above==n.corner;
    if (n.left==n.above) return (leftCorner?0u:1u)+2u*upRun;
    if (leftCorner) return 4u+upRun;
    if (upCorner) return 6u+leftRun;
    return upRun?9u:leftRun?10u:8u;
}
__device__ __forceinline__ U greenContext(const Neighbors& n,Prediction green) {
    return copyGroup(n)*10+(green.context%10);
}
__device__ __forceinline__ U greenCode(const Neighbors& n,U pixel,U errors,U z) {
    return pixel==n.left?256u:pixel==n.above?257u:pixel==n.corner?258u:
           pixel==n.right?259u:!errors?exact:z;
}
__device__ __forceinline__ U greenToken(U code) {
    if (code>=copyFirst) return code==exact?17u:code-copyFirst;
    return code<8?4u+code:9u+(31u-__clz(code));
}
__device__ __forceinline__ U greenBits(U tok) {
    return tok>=12 && tok<=16 ? tok-9 : 0;
}
__device__ __forceinline__ U reference(const Neighbors& n,U label) {
    return label==0?n.left:label==1?n.above:label==2?n.corner:n.right;
}
__device__ __forceinline__ void count(U* hist,U context,U tok,bool live) {
    const U key=context*alphabet+tok;
    const U peers=__match_any_sync(all,live?key:all);
    if (live && threadIdx.x==U(__ffs(peers)-1)) atomicAdd(hist+key,U(__popc(peers)));
}

// One aligned 64-bit record per pixel in raster order. Green uses 9 value
// bits and 7 context bits. R, B and alpha use 8+8 bits. Skipped components
// never update the rANS state.
extern "C" __global__ void gsc_analyze(const B* src,U W,U Ht,U channels,Record* records,U* hist) {
    const U lane=threadIdx.x;
    Tile tile(W,Ht,medWidth);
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
            const U context=k?pr.context+chromaOffset:greenContext(nb,pr);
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

__device__ __forceinline__ U scan(U v) {
    for (U d=1;d<32;d*=2) {
        U y=__shfl_up_sync(all,v,d);
        if (threadIdx.x>=d) v+=y;
    }
    return v;
}
__device__ __forceinline__ U last(U x) { return __shfl_sync(all,x,31); }

// Normalize each image-wide histogram. Occupied tokens get at least one
// count. The rest are apportioned by cumulative mass with integer rounding.
extern "C" __global__ void gsc_model(U* hist,H* model) {
    U m=blockIdx.x,k=threadIdx.x, id=m*alphabet+k;
    U count=k<alphabet?hist[id]:0;
    U sum=scan(count), n=last(sum);
    if (!n && !k) count=1;
    U active=scan(count ? minimum(m,k) : 0), weight=count>n/scale ? count-n/scale : 0;
    U cumulative=scan(weight), total=last(cumulative);
    if (!total) {
        cumulative=scan(count);
        total=last(cumulative);
    }
    U top=active+U((static_cast<unsigned long long>(cumulative)*(scale-last(active))+total/2)/total);
    U lo=__shfl_up_sync(all,top,1);
    if (!k) lo=0;
    // The renormalization threshold must be a whole number of 16-bit
    // units. Round rare-token ranges up to that quantum and debit the
    // largest range. Its size is at least ceil(4096/18).
    U quantum=minimum(m,k);
    U f=(top-lo+quantum-1)&~(quantum-1);
    U winner=(f<<5)|k;
    for (U d=16;d;d/=2) winner=max(winner,__shfl_xor_sync(all,winner,d));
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

extern "C" __global__ void gsc_lookup(const H* model,U* lookup,U* error) {
    U m=blockIdx.x,k=threadIdx.x;
    if (__shfl_sync(all,k?0u:atomicAdd(error,0u),0)) return;
    U count=k<alphabet ? model[m*alphabet+k] : 0;
    U sum=scan(count);
    if (__any_sync(all,count&(minimum(m,k)-1)) || last(sum)!=scale) {
        if (!k) atomicOr(error,8u);
        return;
    }
    U next=__shfl_down_sync(all,sum,1);
    if (k<alphabet && !(k&1)) lookup[(k>>1)*models+m]=sum|(next<<16);
}
__device__ __forceinline__ U pick(const U* boundary,U m,U r) {
    // Each halfword compares the 12-bit slot with one end point. Setting
    // both guard bits prevents a borrow across packed 16-bit halves.
    U pair=0x80008000u|r|(r<<16);
    U bits=0;
    #pragma unroll
    for(U j=0;j<9;++j) bits+=((pair-boundary[j*models+m])>>15)&0x10001;
    const U sym=(bits+(bits>>16))&31;
    U stop=boundary[(sym>>1)*models+m];
    U prev=boundary[(sym?sym-1:0)/2*models+m];
    U hi=(stop>>((sym&1)<<4))&65535;
    U lo=(sym&1)?(stop&65535):(sym?prev>>16:0);
    return ((hi-lo)<<17)|(lo<<5)|sym;
}

__device__ __forceinline__ U read16(const B* p) { return U(p[0]) | U(p[1])<<8; }
__device__ __forceinline__ U read32(const B* p) { return read16(p) | read16(p+2)<<16; }
__device__ __forceinline__ void put16(B* p,U x) { p[0]=B(x);p[1]=B(x>>8); }
__device__ __forceinline__ void put32(B* p,U x) { put16(p,x);put16(p+2,x>>16); }
__device__ __forceinline__ U rank(U votes) { return __popc(votes & ((1u<<threadIdx.x)-1)); }

#include "state_flush.cuh"
__device__ __forceinline__ bool emit(B* out,U& available,U& state,bool need) {
    U mask=__ballot_sync(all,need);
    U bytes=__popc(mask)*2;
    if (bytes+flush::reserve>available) return false;
    available-=bytes;
    if (need) {
        put16(out+available+rank(mask)*2,state);
        state>>=16;
    }
    return true;
}

}

namespace gsc_pred {
// Load channel distributions in parallel before updating the shared rANS state.
struct Event {
    U freq,lo,bits,tail,reciprocal,limit;
    template<bool green>
    __device__ __forceinline__ void prepare(U entry,const U* model) {
        const bool active=entry!=skip;
        const U symbol=active?(green?entry&511:entry&255):0;
        const U tok=green?greenToken(symbol):token(symbol);
        bits=green?greenBits(tok):suffix(tok);
        const U context=entry>>(green?9:8);
        const U idx=context*alphabet+tok;
        const U pdf=active?model[idx]:(scale<<16);
        reciprocal=active?model[idx+models*alphabet]:all/scale;
        freq=pdf>>16;lo=pdf&65535;
        limit=freq<<(32-precision-bits);
        tail=symbol&((1u<<bits)-1);
    }
    __device__ __forceinline__ bool push(B* out,U& at,U& state) const {
        bool ok=emit(out,at,state,limit && state>=limit);
        state=(state<<bits)|tail;
        U q=__umulhi(state,reciprocal);
        U r=state-q*freq;
        if(r>=freq){r-=freq;++q;}
        state=q*scale+r+lo;
        return ok;
    }
};

// A tag and compact states precede the interleaved 16-bit words. Store
// an uncompressed rectangle if coding it would take more space.
extern "C" __global__ void gsc_pred_encode(const B* src,U W,U Ht,U channels,
                                           const Record* records,const U* model,
                                           B* slots,U* sizes,U width) {
    const U lane=threadIdx.x;
    Tile tile(W,Ht,width);
    U bytes=tile.w*tile.h*channels,at=bytes;
    B* out=slots+(blockIdx.x+1)*pitch(width)-bytes;
    U state=lower;
    flush::Encoder stateHeader(bytes);
    bool keep=bytes>flush::reserve;
    for (U t=tile.steps();t-- && keep;) {
        stateHeader.enter(out,at,state,t,tile.w);
        const U first=tile.activeStart(t),end=tile.activeEnd(t);
        const bool live=lane>=first && lane<end;
        const U i=(tile.y+lane)*W+tile.x+t-2*lane;
        const Record items=live?records[i]:~Record(0);
        Event g,r,b,a;
        g.prepare<true>(H(items),model);
        r.prepare<false>(H(items>>16),model);
        b.prepare<false>(H(items>>32),model);
        if(channels==4) {
            a.prepare<false>(H(items>>48),model);
            keep&=a.push(out,at,state);
        }
        keep&=b.push(out,at,state);
        keep&=r.push(out,at,state);
        keep&=g.push(out,at,state);
    }
    if (keep) {
        stateHeader.finish(out,at,state,tile.h);
        if (!lane) sizes[blockIdx.x]=bytes-at;
    } else {
        if (!lane) { out[-1]=0; sizes[blockIdx.x]=bytes+1; }
        for (U i=lane;i<tile.w*tile.h;i+=32) {
            U ofs=((tile.y+i/tile.w)*W+tile.x+i%tile.w)*channels;
            storePixel(out+i*channels,channels,loadPixel(src+ofs,channels));
        }
    }
}

extern "C" __global__ void gsc_pred_compact(const B* slots,U* frame) {
    const U* offsets=frame+gsc_layout::headerBytes/4+frame[8]/4;
    B* payload=reinterpret_cast<B*>(frame+gsc_layout::headerBytes/4+frame[8]/4+frame[7]+1);
    U i=blockIdx.x, a=offsets[i], n=offsets[i+1]-a;
    for (U j=threadIdx.x;j<n;j+=blockDim.x)
        payload[a+j]=slots[(i+1)*pitch(frame[1]==gsc_layout::regression?fitWidth:medWidth)-n+j];
}

__device__ __forceinline__ void fail(U* error) {
    if (!threadIdx.x) atomicOr(error,8u);
}
template<class Trace>
__device__ __forceinline__ void decodeRegion(const B* payload,U length,const U* offsets,
                                             U W,U Ht,U channels,const U* lookup,
                                             B* dst,U* error,const short* coeff) {
    const U lane=threadIdx.x;
    if (__shfl_sync(all,lane?0u:atomicAdd(error,0u),0)) return;
    const Tile tile(W,Ht,coeff?fitWidth:medWidth);
    const U id=blockIdx.x,a=offsets[id],b=offsets[id+1];
    const U raw=tile.w*tile.h*channels;
    if (b<=a || b>length || (!id && a) || (id+1==gridDim.x && b!=length)) {fail(error);return;}
    const B* in=payload+a;
    const U size=b-a;
    if (!in[0]) {
        if (size!=raw+1) {fail(error);return;}
        for (U j=lane;j<tile.w*tile.h;j+=32) {
            const U ofs=((tile.y+j/tile.w)*W+tile.x+j%tile.w)*channels;
            storePixel(dst+ofs,channels,loadPixel(in+1+j*channels,channels));
        }
        return;
    }
    U state,at;
    flush::Decoder stateHeader;
    if (size>raw || !stateHeader.begin(in,size,tile.h,state,at)) {fail(error);return;}
    __shared__ U local[9*models];
    for (U j=lane;j<9*models;j+=32) local[j]=lookup[j];
    __syncwarp();
    Trace history;
    for (U t=0;t<tile.steps();++t) {
        const U x=t-2*lane;
        const bool live=x<tile.w && lane<tile.h;
        const auto nb=history.neighbors(x,lane,tile.w);
        U pixel=0,errors=0,cross=0,copy=0;
        bool literal=true,copied=false;
        int previous=0;
        #pragma unroll
        for (U k=0;k<4;++k) {
            if (k>=channels) break;
            const Prediction pr=nb.predict(k,pixel,cross,coeff,x&&lane,previous);
            const U context=k?pr.context+chromaOffset:greenContext(nb,pr);
            const bool active=live && literal;
            const U r=state&(scale-1);
            const U pdf=active?pick(local,context,r):(scale<<17);
            const U tok=pdf&31, bits=k?suffix(tok):greenBits(tok);
            state=(pdf>>17)*(state>>precision)+r-((pdf>>5)&4095);
            const U tail=state&((1u<<bits)-1);
            U z;
            if (!k) {
                copied=tok<4;
                literal=tok>=4 && tok<17;
                copy=reference(nb,tok);
                z=bits?(1u<<bits)+tail:tok>=4?tok-4:0;
            } else {
                z=tok<8?tok:((2u+(tok&1))<<bits)+tail;
            }
            state>>=bits;
            if (!stateHeader.refill(in,size,at,state,active)) {fail(error);return;}
            const int sample=pr.reverse?255-unfold(z,255-pr.p):unfold(z,pr.p);
            const int v=copied?channel(copy,k):literal?sample:pr.p;
            previous=v-pr.p;
            const U mag=abs(v-pr.p);
            pixel|=U(v)<<(8*k);
            errors|=mag<<(8*k);
            if (k<2) cross+=mag*(k+1);
        }
        if (!stateHeader.leave(t,tile.w,at,state)) {fail(error);return;}
        if (live) storePixel(dst+((tile.y+lane)*W+tile.x+x)*channels,channels,pixel);
        history.push(live?pixel:0,live?errors:0);
    }
    if (__any_sync(all,state!=lower) || at!=size || stateHeader.pending) fail(error);
}

extern "C" __global__ void gsc_pred_decode(const B* payload,U length,const U* offsets,
                                           U W,U Ht,U channels,const U* lookup,
                                           B* dst,U* error) {
    decodeRegion<History>(payload,length,offsets,W,Ht,channels,lookup,dst,error,nullptr);
}
} // namespace gsc_pred
