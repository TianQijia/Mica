// GSC1 block placement and CRC-32/ISO-HDLC. Pointers and all sizes, including
// the prefix table and the two checksums, stay on the device.
#include "frame_layout.cuh"
namespace gsc_frame {
using U = unsigned;
using B = unsigned char;
constexpr U mask = 0xffffffffu;
constexpr U page = gsc_layout::chunkBytes;
constexpr U head = gsc_layout::headerBytes;
constexpr U code = gsc_layout::magic;

// x^0 is the high bit in the reflected representation.
__device__ __forceinline__ U product(U a, U b) {
    U out = 0;
    for (U bit = 1u << 31; bit; bit >>= 1) {
        if (a & bit) out ^= b;
        b = (b >> 1) ^ ((0u - (b & 1u)) & 0xedb88320u);
    }
    return out;
}

// One Kiword per power of two. Table k advances a CRC by 2^k bytes.
// The k=2 table also processes four adjacent bytes in a single step.
extern "C" __global__ void gsc_crc_table(U* table) {
    U id = blockIdx.x * blockDim.x + threadIdx.x;
    if (id >= 1024) return;
    U op = 1u << 23;
    for (U k = 0; k < 32; ++k) {
        table[k * 1024 + id] = product(op, (id & 255) << ((id >> 8) * 8));
        op = product(op, op);
    }
}

__device__ __forceinline__ U step(U v, const U* t) {
    return t[v & 255] ^ t[256 + ((v >> 8) & 255)] ^
           t[512 + ((v >> 16) & 255)] ^ t[768 + (v >> 24)];
}
__device__ __forceinline__ U shift(U v, U n, const U* t) {
    while (n) {
        U bit = __ffs(n) - 1;
        v = step(v, t + bit * 1024);
        n &= n - 1;
    }
    return v;
}
__device__ __forceinline__ U load(const B* p) {
    return U(p[0]) | U(p[1]) << 8 | U(p[2]) << 16 | U(p[3]) << 24;
}
__device__ __forceinline__ void put(B* p, U value) {
    for (U i = 0; i < 4; ++i) p[i] = B(value >> (8 * i));
}
__device__ __forceinline__ U crc(const B* p, U n, const U* table) {
    U v = mask;
    while (n >= 4) {
        v = step(v ^ load(p), table + 2048);
        n -= 4;
        p += 4;
    }
    while (n--) v = (v >> 8) ^ table[(v ^ *p++) & 255];
    return v ^ mask;
}
__device__ __forceinline__ U reduce(U x) {
    __shared__ U partial[8];
    U i = threadIdx.x, lane = i & 31;
    for (U d = 16; d; d >>= 1) x ^= __shfl_xor_sync(mask, x, d);
    if (!lane) partial[i >> 5] = x;
    __syncthreads();
    if (i >= 32) return 0;
    x = i < 8 ? partial[i] : 0;
    for (U d = 4; d; d >>= 1) x ^= __shfl_xor_sync(mask, x, d);
    return x;
}

// Each CTA handles 16 KiB. The last one can end at any byte.
// For encoding, a non-null dynamicSize points to the device's packet size
// (including its four-byte trailer). No host copy is needed to schedule CRCs.
extern "C" __global__ void gsc_crc(const B* src, U limit, const U* dynamicSize,
                                   const U* table, U* sums) {
    U n = dynamicSize ? min(limit, *dynamicSize - 4) : limit;
    U base = blockIdx.x * page;
    if (base >= n) return;
    U begin = base + threadIdx.x * 64;
    U end = min(n, begin + 64);
    U v = 0;
    if (begin < end) {
        v = crc(src + begin, end - begin, table);
        v = shift(v, min(n, base + page) - end, table);
    }
    U out = reduce(v);
    if (!threadIdx.x) sums[blockIdx.x] = out;
}

extern "C" __global__ void gsc_crc_finish(U limit, const U* dynamicSize,
                                          const U* table, const U* sums,
                                          B* dest, U* error) {
    U n = dynamicSize ? min(limit, *dynamicSize - 4) : limit;
    U v = 0;
    for (U i = threadIdx.x; i * page < n; i += 256)
        v ^= shift(sums[i], n - min(n, (i + 1) * page), table);
    U output = reduce(v);
    if (!threadIdx.x) {
        B* p = dest + (dynamicSize ? n : 0);
        if (error) {
            if (load(p) != output) atomicOr(error, 2u);
        } else put(p, output);
    }
}

// The prefix scan is bounded by the number of chunks in one batch. A
// single CTA scans uniform groups of 256 and adds the previous group sum.
extern "C" __global__ void gsc_scan(U* frame, const U* sizes, U blocks, U raw,
                                    U mode, U width, U height, U stride, U channels,
                                    U aux, U* total) {
    U t = threadIdx.x;
    if (mode == gsc_layout::predictive || mode == gsc_layout::regression)
        aux = total[1] + (mode == gsc_layout::regression ? gsc_layout::coefficientBytes : 0);
    U* offsets = frame + head / 4 + aux / 4;
    __shared__ U sums[8];
    U carry = 0;
    for (U i = 0; i < blocks; i += 256) {
        U v = i + t < blocks ? sizes[i + t] : 0;
        U x = v;
        for (U d = 1; d < 32; d *= 2) {
            U y = __shfl_up_sync(mask, x, d);
            if ((t & 31) >= d) x += y;
        }
        if ((t & 31) == 31) sums[t / 32] = x;
        __syncthreads();
        U before = carry;
        #pragma unroll
        for (U j = 0; j < 8; ++j) {
            if (j < t / 32) before += sums[j];
            carry += sums[j];
        }
        if (i + t < blocks) offsets[i + t] = before + x - v;
        __syncthreads();
    }
    if (!t) {
        frame[0] = code;
        frame[1] = mode;
        frame[2] = raw;
        frame[3] = width;
        frame[4] = height;
        frame[5] = stride;
        frame[6] = channels;
        frame[7] = blocks;
        frame[8] = aux;
        frame[9] = carry;
        // Word 10 holds the CRC of the original bytes.
        offsets[blocks] = carry;
        *total = head + aux + (blocks + 1) * 4 + carry + 4;
    }
}
extern "C" __global__ void gsc_compact(const B* slots, U pitch, const U* offsets,
                                       B* payload) {
    U i = blockIdx.x;
    U a = offsets[i], n = offsets[i + 1] - a;
    for (U j = threadIdx.x; j < n; j += blockDim.x)
        payload[a + j] = slots[i * pitch + j];
}
}
