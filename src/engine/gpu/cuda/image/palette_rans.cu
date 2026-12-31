// GSC1 mode 4: predictive palette indices.
// One 256-thread CTA per 512 x 32 region. Source indices are produced by
// pal_map. The palette and the 4-byte model per color are stored in frame aux.
// All device pointers except index and payload point to aligned u32 buffers.
// The lookup buffer needs 40 KiB: 8*4096 bytes and 8*256 model words.
#include "math.cuh"
#include "palette.cuh"
namespace gsc_pal_ans {
constexpr U reciprocal = model + bins * contexts;
__device__ __forceinline__ void fail(U* error) {
    if (!threadIdx.x) atomicOr(error, 4u);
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
template<bool encode>
__device__ __forceinline__ void makeTable(U* work, const U* weights, U k, U* lookup, U* error) {
    const U t=threadIdx.x, c=blockIdx.x;
    B* symbols=reinterpret_cast<B*>(lookup);
    U* values=lookup?lookup+8192:nullptr;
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
            for (U i=t;i<scale;i+=256) symbols[c*scale+i]=0;
            values[c*bins+t]=absent;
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
        // The low byte still carries the index, followed by 12-bit
        // (frequency - 1) and 12-bit cumulative frequency.
        const U entry=t|((freq-1)<<8)|(start<<20);
        values[c*bins+t]=entry;
        const U lane=t&31;
        U large=__ballot_sync(mask,freq>32);
        if (freq<=32) for (U i=0;i<freq;++i) symbols[c*scale+start+i]=B(t);
        while (large) {
            const U owner=__ffs(large)-1;
            const U pos=__shfl_sync(mask,start,owner);
            const U n=__shfl_sync(mask,freq,owner);
            const U item=__shfl_sync(mask,t,owner);
            for (U i=lane;i<n;i+=32) symbols[c*scale+pos+i]=B(item);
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

// Wire-compatible GSC1 mode 4. Launch one CTA of 256 threads per region.
// The first pass computes all diagonal symbols. A warp then encodes them
// in reverse order, reusing retired symbol words for the renormalization
// stream. No emitted word can precede the remaining unread symbols.
namespace gsc_pal_ans {
__device__ __forceinline__ U diagonals(U d,U h) {
    U p=min(d,h);
    return p*(d+d+1-p)/2;
}
}
extern "C" __global__ void pal_ans_encode(const unsigned char* index, unsigned width,
                                          unsigned height, unsigned k, const unsigned* work,
                                          unsigned char* slots, unsigned* sizes) {
    using namespace gsc_pal_ans;
    const U lane=threadIdx.x;
    if (blockDim.x!=256 || !valid(width,height,k) ||
        blockIdx.x>=groups(width,side)*groups(height,rows)) return;
    const Region t(blockIdx.x,width,height);
    const U n=t.w*t.h;
    const B* input=index+t.y*width+t.x;
    B* out=slots+Wide(blockIdx.x)*pitch;
    __shared__ unsigned short pool[16384];
    __shared__ U models[4096];
    for (U j=lane;j<4096;j+=256) models[j]=work[model+j];
    U different=0;
    const U first=input[0];
    for (U i=lane;i<n;i+=256) {
        U y=i/t.w,x=i-y*t.w,d=x+y;
        const B* q=input+y*width+x;
        different|=U(*q)^first;
        U lo=d<t.w?0:d-t.w+1;
        U offset=diagonals(d,t.h)-(lo?diagonals(lo-1,t.h):0);
        pool[offset+y-lo]=static_cast<unsigned short>(symbol(q,x,y,width,k));
    }
    const bool mono=!__syncthreads_or(different!=0);
    if (lane>=32) return;
    bool raw=4*t.h>=n;
    U state=low,words=0,position=n;
    for (int d=int(t.w+t.h)-2;!raw && d>=0;d-=4) {
        // Prefetch four diagonals before the dependent rANS steps.
        U symbols[4],entries[4],inverse[4];
        bool live[4];
        #pragma unroll
        for (U j=0;j<4;++j) {
            const bool exists=U(d)>=j;
            U diagonal=exists?U(d)-j:0;
            U lo=diagonal<t.w?0:diagonal-t.w+1, hi=min(t.h,diagonal+1);
            live[j]=exists && lane>=lo && lane<hi;
            if (exists) position-=hi-lo;
            symbols[j]=live[j]?pool[position+lane-lo]:0;
        }
        #pragma unroll
        for (U j=0;j<4;++j) {
            entries[j]=models[symbols[j]];
            inverse[j]=models[2048+symbols[j]];
        }
        __syncwarp();
        #pragma unroll
        for (U j=0;j<4;++j) {
            bool emit=live[j] && state>=((entries[j]>>precision)<<(31-precision));
            U todo=__ballot_sync(mask,emit);
            words+=__popc(todo);
            raw=4*t.h+2*words>=n;
            if (raw) break;
            if (emit) {
                pool[16384-words+rank(todo,lane)]=static_cast<unsigned short>(state);
                state>>=16;
            }
            if (live[j]) state=advance(state,entries[j],inverse[j]);
        }
    }
    __syncwarp();
    if (raw) {
        if (!lane) {out[0]=0;sizes[blockIdx.x]=n+1;}
        for(U i=lane;i<n;i+=32)out[1+i]=input[(i/t.w)*width+i%t.w];
    } else if (mono) {
        if (!lane) {out[0]=1;out[1]=B(first);sizes[blockIdx.x]=2;}
    } else {
        if (!lane) {out[0]=2;sizes[blockIdx.x]=1+4*t.h+2*words;}
        if (lane<t.h) put32(out+1+4*lane,state);
        for(U i=lane;i<words;i+=32)put16(out+1+4*t.h+2*i,pool[16384-words+i]);
    }
}

extern "C" __global__ void pal_ans_decode(const unsigned char* payload, unsigned length,
                                          const unsigned* offsets, unsigned width,
                                          unsigned height, unsigned k, const unsigned* lookup,
                                          unsigned char* index, unsigned* error) {
    using namespace gsc_pal_ans;
    if (!valid(width,height,k) || blockDim.x!=256) { fail(error); return; }
    const U blocks=groups(width,side)*groups(height,rows);
    if (blockIdx.x>=blocks) return;
    const Region t(blockIdx.x,width,height);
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
        for (U i=lane;i<n;i+=256) {
            const U value=src[mode?1:1+i];
            bad|=U(value>=k);
            out[(i/t.w)*width+i%t.w]=B(value);
        }
        if (__syncthreads_or(bad)) fail(error);
        return;
    }
    const U pos=1+4*t.h;
    if (mode!=2 || size<pos || size>n || ((size-pos)&1)) { fail(error); return; }
    // A byte per slot selects the frequency tuple. Each CTA stages the
    // 40 KiB model and the first 4096 words of the renormalization stream.
    __shared__ U dense[8192],value[2048];
    __shared__ unsigned short stream[4096];
    const B* symbols=reinterpret_cast<const B*>(dense);
    for (U i=lane;i<8192;i+=256)dense[i]=lookup[i];
    for (U i=lane;i<2048;i+=256)value[i]=lookup[8192+i];
    const U words=(size-pos)>>1;
    const B* body=src+pos;
    for (U i=lane;i<min(words,4096u);i+=256)stream[i]=static_cast<unsigned short>(read16(body+2*i));
    __syncthreads();
    if (lane>=32) return;

    U state=lane<t.h?read32(src+1+4*lane):low;
    if (__any_sync(mask,state<low || state>=0x80000000u)) { fail(error); return; }
    // One row per lane. At diagonal d the previous lane has already
    // reconstructed the pixel immediately above. No inter-warp barrier.
    U l=0,ul=0,used=0,bad=0;
    for (U d=0;d<t.w+t.h-1;++d) {
        const U x=d-lane;
        const bool live=lane<t.h && x<t.w;
        U u=__shfl_up_sync(mask,l,1);
        if (!lane) u=0;
        const U c=above(l,u,ul);
        const U slot=state&(scale-1);
        const U token=symbols[c*scale+slot];
        const U entry=value[c*256+token];
        bad|=live && entry==absent;
        const U freq=((entry>>8)&(scale-1))+1, start=entry>>20;
        U prev=freq*(state>>precision)+slot-start;
        const bool refill=live && prev<low;
        const U todo=__ballot_sync(mask,refill);
        const U count=__popc(todo);
        if (count>words-used) {fail(error);return;}
        if (refill) {
            U p=used+rank(todo,lane);
            prev=(prev<<16)|(p<4096?stream[p]:read16(body+2*p));
        }
        used+=count;
        if (live) {
            l=restore(token,predict(l,u,ul),k);
            out[lane*width+x]=B(l);
            ul=u;
            state=prev;
        }
    }
    if (used!=words || __any_sync(mask,bad||state!=low)) fail(error);
}
