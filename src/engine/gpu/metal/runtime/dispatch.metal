#include <metal_stdlib>
using metal::min;
using metal::max;
using metal::abs;
using metal::clz;
using metal::ctz;
using metal::popcount;
using metal::reverse_bits;
using metal::simd_all;
using metal::simd_any;
using metal::simd_shuffle;
using metal::simd_shuffle_up;
using metal::simd_shuffle_down;
using metal::simd_shuffle_xor;
using metal::mem_flags;
using metal::memory_order_relaxed;
using metal::atomic_uint;

// One aligned slot per argument, in Context::run order. Tier-2 argument
// buffers also accept null pointers and byte-aligned slices.
#define GSC_KERNEL(name) [[host_name(#name)]] kernel void name(constant name##Args& args [[buffer(0)]], \
    uint tid [[thread_index_in_threadgroup]], uint gid [[threadgroup_position_in_grid]], \
    uint groupSize [[threads_per_threadgroup]], uint groupCount [[threadgroups_per_grid]])

inline uint ballot(bool ok) { return uint(metal::simd_vote::vote_t(metal::simd_ballot(ok))); }
inline uint funnel(uint lo, uint hi, uint n) {
    n &= 31;
    return n ? ((lo >> n) | (hi << (32-n))) : lo;
}
inline void syncLanes() { metal::simdgroup_barrier(mem_flags::mem_threadgroup | mem_flags::mem_device); }
inline void syncGroup() { metal::threadgroup_barrier(mem_flags::mem_threadgroup | mem_flags::mem_device); }

inline bool groupAny(bool value, threadgroup uint *votes, uint tid, uint size) {
    bool active = simd_any(value);
    if (!(tid & 31)) votes[tid >> 5] = active;
    syncGroup();
    bool result = false;
    for (uint j = 0; j < size / 32; ++j) result |= votes[j] != 0;
    syncGroup();
    return result;
}

// Intersect the votes for each bit of a small dictionary key. The caller
// chooses enough bits to include any out-of-range sentinel.
template<uint bits> inline uint peersOf(uint key) {
    uint matches = ~0u;
    #pragma unroll
    for (uint i = 0; i < bits; ++i) {
        bool one = (key >> i) & 1;
        uint mask = ballot(one);
        matches &= one ? mask : ~mask;
    }
    return matches;
}

inline uint addWord(device uint* p, uint n) {
    return metal::atomic_fetch_add_explicit((device atomic_uint*)p, n, memory_order_relaxed);
}
inline uint addWord(threadgroup uint* p, uint n) {
    return metal::atomic_fetch_add_explicit((threadgroup atomic_uint*)p, n, memory_order_relaxed);
}
inline uint exchangeWord(device uint* p, uint n) {
    return metal::atomic_exchange_explicit((device atomic_uint*)p, n, memory_order_relaxed);
}
inline void setBits(device uint* p, uint n) {
    metal::atomic_fetch_or_explicit((device atomic_uint*)p, n, memory_order_relaxed);
}
inline void setBits(threadgroup uint* p, uint n) {
    metal::atomic_fetch_or_explicit((threadgroup atomic_uint*)p, n, memory_order_relaxed);
}
inline uint compareWord(device uint* p, uint expected, uint desired) {
    uint value = expected;
    while (!metal::atomic_compare_exchange_weak_explicit((device atomic_uint*)p, &value, desired,
            memory_order_relaxed, memory_order_relaxed) && value == expected) {}
    return value;
}

struct gsc_copyArgs { device uchar* dst; const device uchar* src; alignas(8) uint size; };
GSC_KERNEL(gsc_copy) {
    uint i = (gid * groupSize + tid) * 16;
    if (i >= args.size) return;
    if (args.size - i < 16) {
        for (; i < args.size; ++i) args.dst[i] = args.src[i];
        return;
    }
    #pragma unroll
    for (uint j = 0; j < 16; j += 4)
        *reinterpret_cast<device packed_uchar4*>(args.dst+i+j) =
            *reinterpret_cast<device const packed_uchar4*>(args.src+i+j);
}
struct gsc_fillArgs { device uchar* dst; alignas(8) uint value; alignas(8) uint size; };
GSC_KERNEL(gsc_fill) {
    uint i = (gid * groupSize + tid) * 16;
    if (i >= args.size) return;
    if (args.size - i < 16) {
        for (; i < args.size; ++i) args.dst[i] = uchar(args.value);
        return;
    }
    #pragma unroll
    for (uint j = 0; j < 16; j += 4)
        *reinterpret_cast<device packed_uchar4*>(args.dst+i+j) = packed_uchar4(uchar(args.value));
}

// All helpers using laneId execute with the complete 32-lane SIMD group.
inline uint laneId() { return metal::simd_prefix_exclusive_sum(1u); }
inline uint firstSet(uint bits) { return bits ? ctz(bits) + 1 : 0; }
inline void minWord(threadgroup uint* p, uint n) {
    metal::atomic_fetch_min_explicit((threadgroup atomic_uint*)p, n, memory_order_relaxed);
}
