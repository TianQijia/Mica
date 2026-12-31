// GSC1 mode 4: predictive palette indices.
// One independent 512 x 32 region per warp. Source indices are produced by
// pal_map. The palette and the 4-byte model per color are stored in frame aux.
// All device pointers except index and payload point to aligned u32 buffers.
namespace gsc_pal_ans {
using B = unsigned char;
using U = unsigned;
using Wide = unsigned long long;
constexpr U mask = 0xffffffffu, side = 512, rows = 32;
constexpr U pitch = side * rows + 4, precision = 12, scale = 1u << precision;
constexpr U low = 1u << 15, bins = 256, contexts = 8;
constexpr U model = bins, reciprocal = model + bins * contexts;
constexpr U absent = 0xffffffffu;

__device__ __forceinline__ U groups(U n, U k) { return (n + k - 1) / k; }
__device__ __forceinline__ bool valid(U w, U h, U k) {
    return w && w <= 32768 && h && h <= 32768 && w * h <= (1u << 28) && k && k <= 256;
}
__device__ __forceinline__ void fail(U* error) {
    if (!threadIdx.x) atomicOr(error, 4u);
}
__device__ __forceinline__ U read16(const B* p) { return U(p[0]) | (U(p[1]) << 8); }
__device__ __forceinline__ U read32(const B* p) { return read16(p) | (read16(p+2) << 16); }
__device__ __forceinline__ void put16(B* p, U v) { p[0] = B(v); p[1] = B(v >> 8); }
__device__ __forceinline__ void put32(B* p, U v) { put16(p,v); put16(p+2,v >> 16); }

struct Region {
    U x, y, w, h;
    __device__ Region(U width, U height) {
        const U nx = groups(width, side);
        x = blockIdx.x % nx * side;
        y = blockIdx.x / nx * rows;
        w = min(width - x, side);
        h = min(height - y, rows);
    }
};
__device__ __forceinline__ U above(U l, U u, U ul) {
    const U d = U(abs(int(l) - int(ul)) + abs(int(u) - int(ul)));
    return min(7u, U(31 - __clz(d + 1)));
}
__device__ __forceinline__ U predict(U l, U u, U ul) {
    return U(max(int(min(l,u)), min(int(max(l,u)), int(l+u) - int(ul))));
}
// Rank the two-sided interval around prediction first, then the single
// remaining side. This is a permutation of [0,k) for every prediction.
__device__ __forceinline__ U residual(U index, U p, U k) {
    const U m = min(p, k-1-p), d = U(abs(int(index)-int(p)));
    return d > m ? d+m : 2*d-U(index<p);
}
__device__ __forceinline__ U restore(U code, U p, U k) {
    const U m = min(p, k-1-p);
    if (code > 2*m) return p == m ? code : k-1-code;
    return (code & 1) ? p - ((code+1) >> 1) : p + (code >> 1);
}
__device__ __forceinline__ U symbol(const B* q, U x, U y, U stride, U k) {
    const U l = x ? q[-1] : 0;
    const U u = y ? q[-int(stride)] : 0;
    const U ul = x && y ? q[-1-int(stride)] : 0;
    return above(l,u,ul) * bins + residual(q[0], predict(l,u,ul), k);
}

// Each block builds one model. Shared scratch is reused between reductions.
__device__ __forceinline__ U maximum(U x, U* shared) {
    const U t = threadIdx.x;
    for (U d=16; d; d>>=1) x=max(x,__shfl_xor_sync(mask,x,d));
    if (!(t & 31)) shared[t >> 5] = x;
    __syncthreads();
    U m = 0;
    #pragma unroll
    for (U i=0; i<8; ++i) m=max(m,shared[i]);
    __syncthreads();
    return m;
}
__device__ __forceinline__ U scan(U value, U* shared, U& before) {
    const U t=threadIdx.x, lane=t&31;
    U x=value;
    for (U d=1;d<32;d<<=1) {
        U v=__shfl_up_sync(mask,x,d);
        if (lane>=d) x+=v;
    }
    if (lane==31) shared[t>>5]=x;
    __syncthreads();
    before=x-value;
    U total=0;
    #pragma unroll
    for (U i=0;i<8;++i) {
        U v=shared[i];
        if (i<(t>>5)) before+=v;
        total+=v;
    }
    __syncthreads();
    return total;
}
__device__ __forceinline__ U quantize(U maximum, U n) {
    if (!n) return 0;
    const U ratio=(maximum+n/2)/n;
    U e=31-__clz(ratio);
    if (e<14 && (ratio<<6) > (90u<<e)) ++e;
    return 15u-min(e,14u);
}
__device__ __forceinline__ U cumulative(U prefix, U total) {
    // Top 9 bits count the present symbols; 23 bits suffice for up to
    // 256 * 16384 weight. The multiply requires 64 bits before division.
    return (prefix >> 23) + U(Wide(prefix & 0x7fffffu)*(scale-(total >> 23))/(total & 0x7fffffu));
}

template<bool encode>
__device__ __forceinline__ void makeTable(U* work, const U* weights, U k, U* lookup, U* error) {
    const U t=threadIdx.x, c=blockIdx.x;
    if (blockDim.x!=256 || c>=contexts || !k || k>256) {
        if constexpr (!encode) fail(error);
        return;
    }
    __shared__ U shared[8];
    U code;
    if constexpr (encode) {
        const U n=work[model+c*bins+t];
        code=quantize(maximum(n,shared),n);
        if (code) atomicOr(work+t,code<<(4*c));
    } else {
        code=t<k?(weights[t]>>(4*c))&15u:0u;
    }
    const U weight=code?(1u<<(code-1)):0u;
    U unused;
    const U sum=scan(weight,shared,unused);
    if constexpr (!encode) {
        const U highest=maximum(code,shared);
        if ((sum && highest!=15) || (!sum && !c)) fail(error);
    }
    if (!sum) {
        if constexpr (!encode) {
            for (U i=t;i<scale;i+=256) lookup[c*scale+i]=absent;
        }
        return;
    }
    const U value=(U(weight!=0)<<23)+(weight>sum/scale?weight-sum/scale:0);
    U prefix;
    const U total=scan(value,shared,prefix);
    const U start=cumulative(prefix,total), freq=cumulative(prefix+value,total)-start;
    if constexpr (encode) {
        work[model+c*bins+t]=(freq<<precision)|start;
        work[reciprocal+c*bins+t]=freq?0xffffffffu/freq:0u;
    } else {
        // 8-bit index, 12-bit (frequency-1), 12-bit cumulative frequency.
        const U entry=t|((freq-1)<<8)|(start<<20);
        const U lane=t&31;
        U large=__ballot_sync(mask,freq>32);
        if (freq<=32) for (U i=0;i<freq;++i) lookup[c*scale+start+i]=entry;
        while (large) {
            const U owner=__ffs(large)-1;
            const U pos=__shfl_sync(mask,start,owner);
            const U n=__shfl_sync(mask,freq,owner);
            const U item=__shfl_sync(mask,entry,owner);
            for (U i=lane;i<n;i+=32) lookup[c*scale+pos+i]=item;
            large&=large-1;
        }
    }
}
__device__ __forceinline__ U rank(U m, U lane) {
    return __popc(m & ((1u<<lane)-1));
}
__device__ __forceinline__ U advance(U state, U table, U inverse) {
    const U freq=table >> precision;
    U q=__umulhi(state,inverse), r=state-q*freq;
    if (r>=freq) { ++q; r-=freq; }
    return (q<<precision)+r+(table&(scale-1));
}
} // namespace gsc_pal_ans

// The workspace is 4352 u32s, zero-initialized, including the first 256
// words where pal_ans_build leaves the model (only k words are serialized).
extern "C" __global__ void pal_ans_hist(const unsigned char* index, unsigned w,
                                        unsigned h, unsigned k, unsigned* work) {
    using namespace gsc_pal_ans;
    if (!valid(w,h,k) || (blockDim.x&31)) return;
    const U lane=threadIdx.x&31;
    for (U i=blockIdx.x*blockDim.x+(threadIdx.x&~31u); i<w*h; i+=blockDim.x*gridDim.x) {
        const U j=i+lane;
        const U key=j<w*h?symbol(index+j,(j%w)&511,(j/w)&31,w,k):contexts*bins;
        const U peers=__match_any_sync(mask,key);
        if (key<contexts*bins && U(__ffs(peers)-1)==lane)
            atomicAdd(work+model+key,U(__popc(peers)));
    }
}

extern "C" __global__ void pal_ans_build(unsigned* work, unsigned k) {
    gsc_pal_ans::makeTable<true>(work,nullptr,k,nullptr,nullptr);
}

extern "C" __global__ void pal_ans_prepare(const unsigned* weights, unsigned k,
                                           unsigned* lookup, unsigned* error) {
    gsc_pal_ans::makeTable<false>(nullptr,weights,k,lookup,error);
}

extern "C" __global__ void pal_ans_encode(const unsigned char* index, unsigned width,
                                          unsigned height, unsigned k, const unsigned* work,
                                          unsigned char* slots, unsigned* sizes) {
    using namespace gsc_pal_ans;
    const U lane=threadIdx.x;
    if (blockDim.x!=32 || !valid(width,height,k) ||
        blockIdx.x>=groups(width,side)*groups(height,rows)) return;
    const Region t(width,height);
    const U n=t.w*t.h;
    const B* input=index+t.y*width+t.x;
    B* out=slots+Wide(blockIdx.x)*pitch;
    __shared__ unsigned short stream[8192];
    U state=low,words=0,different=0;
    const U first=input[0];
    bool raw=4*t.h>=n;
    for (int d=int(t.w+t.h)-2; !raw && d>=0; --d) {
        const U x=U(d)-lane;
        const bool live=lane<t.h && x<t.w;
        U s=0;
        if (live) {
            const B* q=input+lane*width+x;
            different|=U(*q)^first;
            s=symbol(q,x,lane,width,k);
        }
        const U entry=work[model+s], inv=work[reciprocal+s];
        const bool emit=live && state>=((entry>>precision)<<(31-precision));
        const U todo=__ballot_sync(mask,emit);
        words+=__popc(todo);
        raw=4*t.h+2*words>=n;
        if (raw) break;
        if (emit) {
            stream[8192-words+rank(todo,lane)]=static_cast<unsigned short>(state);
            state>>=16;
        }
        if (live) state=advance(state,entry,inv);
    }
    __syncwarp();
    if (raw) {
        if (!lane) { out[0]=0; sizes[blockIdx.x]=n+1; }
        for (U i=lane;i<n;i+=32) out[1+i]=input[(i/t.w)*width+i%t.w];
    } else if (!__any_sync(mask,different!=0)) {
        if (!lane) { out[0]=1; out[1]=B(first); sizes[blockIdx.x]=2; }
    } else {
        if (!lane) { out[0]=2; sizes[blockIdx.x]=1+4*t.h+2*words; }
        if (lane<t.h) put32(out+1+4*lane,state);
        for (U i=lane;i<words;i+=32)
            put16(out+1+4*t.h+2*i,stream[8192-words+i]);
    }
}

extern "C" __global__ void pal_ans_decode(const unsigned char* payload, unsigned length,
                                          const unsigned* offsets, unsigned width,
                                          unsigned height, unsigned k, const unsigned* lookup,
                                          unsigned char* index, unsigned* error) {
    using namespace gsc_pal_ans;
    if (!valid(width,height,k) || blockDim.x!=32) { fail(error); return; }
    const U blocks=groups(width,side)*groups(height,rows);
    if (blockIdx.x>=blocks) return;
    const Region t(width,height);
    const U n=t.w*t.h, lane=threadIdx.x;
    const U begin=offsets[blockIdx.x], end=offsets[blockIdx.x+1];
    if (begin>=end || end>length || end-begin<2 || end-begin>n+1 ||
        (!blockIdx.x && begin) || (blockIdx.x+1==blocks && end!=length)) {
        fail(error); return;
    }
    const B* src=payload+begin;
    B* out=index+t.y*width+t.x;
    const U mode=src[0], size=end-begin;
    if (mode<=1) {
        if (size!=(mode?2u:n+1)) { fail(error); return; }
        U bad=0;
        for (U i=lane;i<n;i+=32) {
            const U value=src[mode?1:1+i];
            bad|=U(value>=k);
            out[(i/t.w)*width+i%t.w]=B(value);
        }
        if (__any_sync(mask,bad)) fail(error);
        return;
    }
    U pos=1+4*t.h;
    if (mode!=2 || size<pos || size>n || ((size-pos)&1)) { fail(error); return; }
    U state=lane<t.h?read32(src+1+4*lane):low;
    if (__any_sync(mask,state<low || state>=0x80000000u)) { fail(error); return; }
    // One row per lane. At diagonal d the previous lane has already
    // reconstructed the pixel immediately above. No inter-warp barrier.
    U l=0,ul=0;
    for (U d=0;d<t.w+t.h-1;++d) {
        const U x=d-lane;
        const bool live=lane<t.h && x<t.w;
        U u=__shfl_up_sync(mask,l,1);
        if (!lane) u=0;
        const U c=above(l,u,ul);
        const U slot=state&(scale-1);
        const U entry=lookup[c*scale+slot];
        if (__any_sync(mask,live && entry==absent)) { fail(error); return; }
        const U freq=((entry>>8)&(scale-1))+1, start=entry>>20;
        U prev=freq*(state>>precision)+slot-start;
        const bool refill=live && prev<low;
        const U todo=__ballot_sync(mask,refill);
        const U bytes=2*__popc(todo);
        if (bytes>size-pos) { fail(error); return; }
        if (refill) prev=(prev<<16)|read16(src+pos+2*rank(todo,lane));
        pos+=bytes;
        if (live) {
            l=restore(entry&255,predict(l,u,ul),k);
            out[lane*width+x]=B(l);
            ul=u;
            state=prev;
        }
    }
    if (pos!=size || __any_sync(mask,state!=low)) fail(error);
}
