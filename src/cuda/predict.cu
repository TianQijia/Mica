// GSC1 predictive RGB(A). A warp visits diagonals x + 2*y in an independent
// rectangle. Left, up, upper-left and upper-right are all earlier diagonals.
// The decoder obtains those samples from registers, never from another CTA.
namespace gsc_pred {
using B = unsigned char;
using H = unsigned short;
using U = unsigned;
constexpr U all = 0xffffffffu;
constexpr U width = 512, height = 32;
constexpr U pitch = width * height * 4 + 4;
constexpr U models = 160, alphabet = 18, precision = 12, scale = 1 << precision;
constexpr U lower = 1 << 15;

struct Tile {
    U x, y, w, h;
    __device__ Tile(U W, U Ht) {
        U nx = (W + width - 1) / width;
        x = (blockIdx.x % nx) * width;
        y = (blockIdx.x / nx) * height;
        w = min(width, W - x);
        h = min(height, Ht - y);
    }
    __device__ U steps() const { return w + (h - 1) * 2; }
    __device__ U start(U W) const { return y * W + x * h; }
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
__device__ __forceinline__ int channel(U v, U k) { return int((v >> (8 * k)) & 255); }
__device__ __forceinline__ int color(U v, U k) {
    return channel(v, k) - (k == 1 || k == 2 ? int(v & 255) : 0);
}
__device__ __forceinline__ int clamp8(int n) { return max(0, min(255, n)); }
__device__ __forceinline__ int median(int l, int t, int ul) {
    return min(max(l,t), max(min(l,t), l+t-ul));
}
struct Prediction { int p; U context; };
struct Neighbors {
    U left, above, corner, right, west, north, el, et, ed, er;
    __device__ __forceinline__ Prediction predict(U k, U pixel, U cross) const {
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

// Encode-side contexts are stored compactly in forward order. Each warp
// scans the same diagonals in reverse for rANS, including the short edges.
extern "C" __global__ void gsc_analyze(const B* src,U W,U Ht,U channels,H* records,U* hist) {
    const U lane = threadIdx.x;
    Tile tile(W,Ht);
    U pos = tile.start(W) * channels;
    History history;
    for (U t=0;t<tile.steps();++t) {
        U first=tile.activeStart(t), end=tile.activeEnd(t);
        U x=t-2*lane;
        bool live=lane>=first && lane<end;
        U pixel=live ? loadPixel(src+((tile.y+lane)*W+tile.x+x)*channels,channels) : 0;
        Neighbors nb=history.neighbors(x,lane,tile.w);
        U errors=0, cross=0;
        #pragma unroll
        for (U k=0;k<4;++k) {
            if (k>=channels) break;
            Prediction pr=nb.predict(k,pixel,cross);
            int v=channel(pixel,k);
            U sym=fold(v,pr.p);
            U freq=pr.context*alphabet+token(sym);
            U peers=__match_any_sync(all,live?freq:all);
            if (live) {
                records[pos+lane-first]=H(pr.context*256+sym);
                if (lane==U(__ffs(peers)-1)) atomicAdd(hist+freq,__popc(peers));
            }
            U a=abs(v-pr.p);
            errors|=a<<(8*k);
            if (k<2) cross+=a*(k+1);
            pos+=end-first;
        }
        history.push(pixel,errors);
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
    U active=scan(U(count!=0)), weight=count>n/scale ? count-n/scale : 0;
    U cumulative=scan(weight), total=last(cumulative);
    if (!total) {
        cumulative=scan(count);
        total=last(cumulative);
    }
    U top=active+U((static_cast<unsigned long long>(cumulative)*(scale-last(active))+total/2)/total);
    U lo=__shfl_up_sync(all,top,1);
    if (!k) lo=0;
    if (k<alphabet) {
        model[id]=H(top-lo);
        hist[id]=((top-lo)<<16)|lo;
    }
}

extern "C" __global__ void gsc_lookup(const H* model,U* lookup,U* error) {
    U m=blockIdx.x,k=threadIdx.x;
    __shared__ U ends[alphabet];
    if (k<32) {
        U sum=scan(k<alphabet ? model[m*alphabet+k] : 0);
        if (k<alphabet) ends[k]=sum;
    }
    __syncthreads();
    if (ends[alphabet-1]!=scale) {
        if (!k) atomicOr(error, 8u);
        return;
    }
    for (U i=k;i<scale;i+=blockDim.x) {
        U t=0;
        #pragma unroll
        for (U s=0;s<alphabet-1;++s) t+=(i>=ends[s]);
        U lo=t ? ends[t-1] : 0;
        lookup[m*scale+i]=((ends[t]-lo)<<17)|(lo<<5)|t;
    }
}

__device__ __forceinline__ U read16(const B* p) { return U(p[0]) | U(p[1])<<8; }
__device__ __forceinline__ U read32(const B* p) { return read16(p) | read16(p+2)<<16; }
__device__ __forceinline__ void put16(B* p,U x) { p[0]=B(x);p[1]=B(x>>8); }
__device__ __forceinline__ void put32(B* p,U x) { put16(p,x);put16(p+2,x>>16); }
__device__ __forceinline__ U rank(U votes) { return __popc(votes & ((1u<<threadIdx.x)-1)); }

__device__ __forceinline__ bool emit(B* out,U& available,U& state,bool need) {
    U mask=__ballot_sync(all,need);
    U bytes=__popc(mask)*2;
    if (bytes+129>available) return false;
    available-=bytes;
    if (need) {
        put16(out+available+rank(mask)*2,state);
        state>>=16;
    }
    return true;
}
__device__ __forceinline__ bool refill(const B* p,U len,U& at,U& state,bool live) {
    U mask=__ballot_sync(all,live && state<lower);
    U bytes=__popc(mask)*2;
    if (bytes>len-at) return false;
    if (mask&(1u<<threadIdx.x)) state=(state<<16)|read16(p+at+rank(mask)*2);
    at+=bytes;
    return true;
}
}

namespace gsc_pred {
// A byte tag and 32 states precede the interleaved 16-bit words. Blocks
// ending up larger than the original pixels use an uncompressed rectangle.
extern "C" __global__ void gsc_pred_encode(const B* src, U W, U Ht, U channels,
                                           const H* records, const U* model,
                                           B* slots, U* sizes) {
    const U lane=threadIdx.x;
    Tile tile(W,Ht);
    U bytes=tile.w*tile.h*channels, at=bytes;
    U pos=(tile.start(W)+tile.w*tile.h)*channels;
    B* out=slots+(blockIdx.x+1)*pitch-bytes;
    U state=lower;
    bool keep=bytes>129;
    for (U t=tile.steps();t-- && keep;) {
        U first=tile.activeStart(t), end=tile.activeEnd(t);
        bool live=lane>=first && lane<end;
        #pragma unroll
        for (U k=0;k<4;++k) {
            if (k==channels) break;
            pos-=end-first;
            U entry=live?records[pos+lane-first]:0;
            U sym=entry&255, tok=token(sym), bits=suffix(tok);
            U pdf=live?model[(entry>>8)*alphabet+tok]:(scale<<16);
            U freq=pdf>>16, lo=pdf&65535;
            if (!emit(out,at,state,state>=(0x80000000u>>bits))) {keep=false; break;}
            state=(state<<bits)|(sym&((1u<<bits)-1));
            if (!emit(out,at,state,state>=((lower>>precision)<<16)*freq)) {keep=false; break;}
            U q=state/freq;
            state=q*scale+(state-q*freq)+lo;
        }
    }
    if (keep) {
        at-=129;
        if (!lane) {
            out[at]=1;
            sizes[blockIdx.x]=bytes-at;
        }
        put32(out+at+1+4*lane,state);
    } else {
        if (!lane) {
            out[-1]=0;
            sizes[blockIdx.x]=bytes+1;
        }
        for (U i=lane;i<tile.w*tile.h;i+=32) {
            U ofs=((tile.y+i/tile.w)*W+tile.x+i%tile.w)*channels;
            storePixel(out+i*channels,channels,loadPixel(src+ofs,channels));
        }
    }
}

extern "C" __global__ void gsc_pred_compact(const B* slots,const U* offsets,B* payload) {
    U i=blockIdx.x, a=offsets[i], n=offsets[i+1]-a;
    for (U j=threadIdx.x;j<n;j+=blockDim.x)
        payload[a+j]=slots[(i+1)*pitch-n+j];
}

__device__ __forceinline__ void fail(U* error) {
    if (!threadIdx.x) atomicOr(error,8u);
}
extern "C" __global__ void gsc_pred_decode(const B* payload,U length,const U* offsets,
                                           U W,U Ht,U channels,const U* lookup,
                                           B* dst,U* error) {
    U lane=threadIdx.x;
    if (__shfl_sync(all,*error,0)) return;
    Tile tile(W,Ht);
    U i=blockIdx.x, a=offsets[i], b=offsets[i+1];
    U raw=tile.w*tile.h*channels;
    if (b<=a || b>length || (!i&&a) || (i+1==gridDim.x&&b!=length)) {fail(error);return;}
    const B* in=payload+a;
    U size=b-a;
    if (!in[0]) {
        if (size!=raw+1) {fail(error);return;}
        for (U j=lane;j<tile.w*tile.h;j+=32) {
            U ofs=((tile.y+j/tile.w)*W+tile.x+j%tile.w)*channels;
            storePixel(dst+ofs,channels,loadPixel(in+1+j*channels,channels));
        }
        return;
    }
    if (in[0]!=1 || size<129 || size>raw) {fail(error);return;}
    U state=read32(in+1+4*lane), at=129;
    if (__any_sync(all,state<lower || state>=0x80000000u)) {fail(error);return;}
    History history;
    for (U t=0;t<tile.steps();++t) {
        U x=t-2*lane;
        bool live=x<tile.w && lane<tile.h;
        Neighbors nb=history.neighbors(x,lane,tile.w);
        U pixel=0, errors=0, cross=0;
        #pragma unroll
        for (U k=0;k<4;++k) {
            if (k>=channels) break;
            Prediction pr=nb.predict(k,pixel,cross);
            U r=state&(scale-1);
            U pdf=live?lookup[pr.context*scale+r]:(scale<<17);
            U tok=pdf&31, bits=suffix(tok);
            state=(pdf>>17)*(state>>precision)+r-((pdf>>5)&4095);
            if (!refill(in,size,at,state,live)) {fail(error);return;}
            U sym=tok<8 ? tok : ((2u+(tok&1))<<bits) + (state&((1u<<bits)-1));
            state>>=bits;
            if (!refill(in,size,at,state,live)) {fail(error);return;}
            int v=unfold(sym,pr.p);
            U mag=abs(v-pr.p);
            pixel|=U(v)<<(8*k);
            errors|=mag<<(8*k);
            if (k<2) cross+=mag*(k+1);
        }
        if (live) storePixel(dst+((tile.y+lane)*W+tile.x+x)*channels,channels,pixel);
        history.push(live?pixel:0,live?errors:0);
    }
    if (__any_sync(all,state!=lower) || at!=size) fail(error);
}
}
