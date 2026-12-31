#pragma once
// Device-only integer rules. Address spaces are explicit in Metal. CUDA
// resolves them from the pointer at the call site.
#ifdef __METAL_VERSION__
#define GSC_FN inline
#define GSC_DEVICE inline
#define GSC_THREAD thread
#define GSC_CONST constant constexpr
#define GSC_LOCAL threadgroup
#define GSC_GLOBAL device
#else
#define GSC_FN __device__ __forceinline__
#define GSC_DEVICE __device__
#define GSC_THREAD
#define GSC_CONST constexpr
#define GSC_LOCAL
#define GSC_GLOBAL
#endif

namespace gsc_math {
#ifdef __METAL_VERSION__
using Wide = ulong;
#else
using Wide = unsigned long long;
#endif
GSC_FN unsigned leadingZeros(unsigned v) {
#ifdef __METAL_VERSION__
    return metal::clz(v);
#else
    return __clz(v);
#endif
}
GSC_FN unsigned trailingZeros(unsigned v) {
#ifdef __METAL_VERSION__
    return metal::ctz(v);
#else
    return unsigned(__ffs(v)-1);
#endif
}
// Native 32-lane operations used by the shared wire algorithms. All
// participants must execute a vote or barrier at the same program point.
#ifdef __METAL_VERSION__
GSC_FN unsigned lane() { return laneId(); }
GSC_FN unsigned broadcast(unsigned v, unsigned owner) { return metal::simd_shuffle(v, owner); }
GSC_FN unsigned previous(unsigned v, unsigned d = 1) { return metal::simd_shuffle_up(v, d); }
GSC_FN unsigned xorLane(unsigned v, unsigned d) { return metal::simd_shuffle_xor(v, d); }
GSC_FN unsigned highProduct(unsigned a, unsigned b) { return unsigned((Wide(a) * b) >> 32); }
GSC_FN unsigned funnel(unsigned lo, unsigned hi, unsigned n) { return ::funnel(lo, hi, n); }
GSC_FN unsigned population(unsigned v) { return metal::popcount(v); }
GSC_FN unsigned reverse(unsigned v) { return metal::reverse_bits(v); }
GSC_FN unsigned votes(bool hit) { return ballot(hit); }
GSC_FN bool any(bool hit) { return metal::simd_any(hit); }
GSC_FN void sync() { syncLanes(); }
GSC_FN void setBits(device unsigned* p, unsigned v) { ::setBits(p, v); }
#else
GSC_FN unsigned lane() { return threadIdx.x & 31u; }
GSC_FN unsigned broadcast(unsigned v, unsigned owner) { return __shfl_sync(0xffffffffu, v, owner); }
GSC_FN unsigned previous(unsigned v, unsigned d = 1) { return __shfl_up_sync(0xffffffffu, v, d); }
GSC_FN unsigned xorLane(unsigned v, unsigned d) { return __shfl_xor_sync(0xffffffffu, v, d); }
GSC_FN unsigned highProduct(unsigned a, unsigned b) { return __umulhi(a, b); }
GSC_FN unsigned funnel(unsigned lo, unsigned hi, unsigned n) { return __funnelshift_r(lo, hi, n); }
GSC_FN unsigned population(unsigned v) { return __popc(v); }
GSC_FN unsigned reverse(unsigned v) { return __brev(v); }
GSC_FN unsigned votes(bool hit) { return __ballot_sync(0xffffffffu, hit); }
GSC_FN bool any(bool hit) { return __any_sync(0xffffffffu, hit); }
GSC_FN void sync() { __syncwarp(); }
GSC_FN void setBits(unsigned* p, unsigned v) { atomicOr(p, v); }
#endif
}
