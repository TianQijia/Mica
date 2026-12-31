// CUDA kernels for the shared GSC1 predictive coder.
#include "frame_layout.cuh"
#include "math.cuh"
#include "prediction.cuh"
#include "wavefront.cuh"
namespace gsc_pred {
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
    Tile tile(blockIdx.x,W,Ht,medWidth);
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

extern "C" __global__ void gsc_model(U* hist,H* model) {
    U m=blockIdx.x,k=threadIdx.x, id=m*alphabet+k;
    U count=k<alphabet?hist[id]:0;
    normalize(m,k,count,hist,model);
}

__device__ __forceinline__ bool rejected(U* error,U lane) {
    return __shfl_sync(all,lane?0u:atomicAdd(error,0u),0)!=0;
}

extern "C" __global__ void gsc_lookup(const H* model,U* lookup,U* error) {
    U m=blockIdx.x,k=threadIdx.x;
    if (rejected(error,k)) return;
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

__device__ __forceinline__ void fail(U* error) {
    if (!threadIdx.x) atomicOr(error,8u);
}
// Both channel counts can reuse the same packed endpoints in shared memory.
__device__ __forceinline__ const U* prepareLookup(const U* lookup,U lane) {
    __shared__ U local[9*models];
    for (U j=lane;j<9*models;j+=32) local[j]=lookup[j];
    __syncwarp();
    return local;
}
__device__ __forceinline__ U distribution(const U* lookup,U m,U r,bool active) {
    return active?pick(lookup,m,r):(scale<<17);
}

__device__ __forceinline__ U read16(const B* p) { return U(p[0]) | U(p[1])<<8; }
__device__ __forceinline__ U read32(const B* p) { return read16(p) | read16(p+2)<<16; }
__device__ __forceinline__ void put16(B* p,U x) { p[0]=B(x);p[1]=B(x>>8); }
__device__ __forceinline__ void put32(B* p,U x) { put16(p,x);put16(p+2,x>>16); }
__device__ __forceinline__ U rank(U votes, U lane) { return __popc(votes & ((1u<<lane)-1)); }

} // namespace gsc_pred
#include "state_flush.cuh"
#include "predictive_rans.cuh"

namespace gsc_pred {
extern "C" __global__ void gsc_pred_encode(const B* src,U W,U Ht,U channels,
                                           const Record* records,const U* model,
                                           B* slots,U* sizes,U width) {
    encodeRegion(threadIdx.x,blockIdx.x,src,W,Ht,channels,records,model,slots,sizes,width);
}

extern "C" __global__ void gsc_pred_compact(const B* slots,U* frame) {
    const U* offsets=frame+gsc_layout::headerBytes/4+frame[8]/4;
    B* payload=reinterpret_cast<B*>(frame+gsc_layout::headerBytes/4+frame[8]/4+frame[7]+1);
    U i=blockIdx.x, a=offsets[i], n=offsets[i+1]-a;
    for (U j=threadIdx.x;j<n;j+=blockDim.x)
        payload[a+j]=slots[(i+1)*pitch(frame[1]==gsc_layout::regression?fitWidth:medWidth)-n+j];
}

extern "C" __global__ void gsc_pred_decode(const B* payload,U length,const U* offsets,
                                           U W,U Ht,U channels,const U* lookup,
                                           B* dst,U* error) {
    if (channels==3) decodeRegion<History,3>(threadIdx.x,blockIdx.x,gridDim.x,payload,length,offsets,W,Ht,lookup,dst,error,nullptr);
    else decodeRegion<History,4>(threadIdx.x,blockIdx.x,gridDim.x,payload,length,offsets,W,Ht,lookup,dst,error,nullptr);
}
} // namespace gsc_pred
