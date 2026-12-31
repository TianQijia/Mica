// GSC GPU palette candidate. No host-side pixel processing or CUDA headers.
// Launch 1D blocks of 256 threads. pal_finish is exactly one block. All other
// kernels use a grid-stride loop; min(256, ceil(pixels/256)) blocks suffice.
// Begin with a zeroed 8192-byte work buffer, aligned to an 8-byte boundary.
namespace gsc_pal {
using u8 = unsigned char;
using u32 = unsigned;
using u64 = unsigned long long;
constexpr u32 maxPixels = 1u << 28;
constexpr u32 full = 0xffffffffu;
constexpr u32 slots = 512, tableOffset = 264, indexOffset = tableOffset + 2 * slots;
// Header is count, status (0 success, 1 too many colors, 2 invalid), bit
// depth, compact byte count, then count little-endian RGBA color words.
// A 3-channel input has an implicit fourth byte of 255. A 4-channel input
// is preserved literally, including RGB under zero alpha.
__device__ __forceinline__ u32 color(const u8* src, u32 p, u32 channels) {
    const u8* q = src + p * channels;
    return u32(q[0]) | (u32(q[1]) << 8) | (u32(q[2]) << 16) |
           (channels == 4 ? u32(q[3]) << 24 : 0xff000000u);
}
__device__ __forceinline__ u32 bucket(u32 key) {
    key ^= key >> 16;
    key *= 0x9e3779b1u;
    key ^= key >> 15;
    return key & (slots - 1);
}
// Sort lexicographically by G, C0, C2, A; independent of CUDA scheduling.
__device__ __forceinline__ u32 rankColor(u32 key) { return __byte_perm(key, 0, 0x1023); }
__device__ __forceinline__ u32 fromRank(u32 r) { return __byte_perm(r, 0, 0x0132); }
__device__ __forceinline__ u32 depth(u32 count) {
    return count <= 1 ? 0 : count <= 2 ? 1 : count <= 4 ? 2 : count <= 16 ? 4 : 8;
}
__device__ __forceinline__ bool shape(u32 pixels, u32 channels) {
    return pixels && pixels <= maxPixels && (channels == 3 || channels == 4);
}
__device__ __forceinline__ u32 packedBytes(u32 pixels, u32 bits) {
    return (pixels * bits + 7) >> 3;
}
__device__ __forceinline__ void insert(u32* work, u32 key) {
    u64* table = reinterpret_cast<u64*>(work + tableOffset);
    // The presence bit leaves every possible 32-bit pixel representable.
    const u64 entry = (1ull << 32) | key;
    const u32 start = bucket(key);
    for (u32 d = 0; d < slots; ++d) {
        u64 prior = atomicCAS(table + ((start + d) & (slots - 1)), 0ull, entry);
        if (prior == entry) return;
        if (!prior) {
            if (atomicAdd(work, 1u) >= 256u) atomicExch(work + 1, 1u);
            return;
        }
        if ((d & 7) == 7 && atomicAdd(work + 1, 0u)) return;
    }
    atomicExch(work + 1, 1u);
}
__device__ __forceinline__ u32 lookup(const u32* work, u32 key) {
    const u64* table = reinterpret_cast<const u64*>(work + tableOffset);
    const u64 entry = (1ull << 32) | key;
    const u32 start = bucket(key);
    for (u32 d = 0; d < slots; ++d) {
        const u32 pos = (start + d) & (slots - 1);
        if (table[pos] == entry) return pos;
        if (!table[pos]) break;
    }
    return slots;
}
__device__ __forceinline__ u8 unpack(const u8* packed, u32 pixel, u32 bits) {
    if (!bits) return 0;
    const u32 bit = pixel * bits;
    return u8((u32(packed[bit >> 3]) >> (bit & 7)) & ((1u << bits) - 1));
}

template<bool compact>
__device__ __forceinline__ void expand(const u8* src, u32 length, u32 pixels, u32 channels,
                                       const u32* palette, u32 count, u32 bits,
                                       u8* dst, u32* error) {
    const u32 i = blockIdx.x * blockDim.x + threadIdx.x;
    if (!shape(pixels, channels) || count == 0 || count > 256 || count > pixels ||
        (compact && bits != depth(count)) || length != packedBytes(pixels, bits)) {
        if (!i) atomicOr(error, 1u);
        return;
    }
    const u32 step = blockDim.x * gridDim.x;
    for (u32 j = i; j < count; j += step) {
        const u32 key = palette[j];
        if ((channels == 3 && (key >> 24) != 255) ||
            (j && rankColor(palette[j - 1]) >= rankColor(key))) atomicOr(error, 1u);
    }
    if constexpr (compact) {
        const u32 used = (pixels * bits) & 7;
        if (!i && used && (src[length - 1] >> used)) atomicOr(error, 1u);
    }
    for (u32 j = i; j < pixels; j += step) {
        const u32 idx = compact ? unpack(src, j, bits) : src[j];
        if (idx >= count) {
            atomicOr(error, 1u);
            continue;
        }
        const u32 key = palette[idx];
        u8* q = dst + channels * j;
        q[0] = u8(key);
        q[1] = u8(key >> 8);
        q[2] = u8(key >> 16);
        if (channels == 4) q[3] = u8(key >> 24);
    }
}
} // namespace gsc_pal

extern "C" __global__ void pal_find(const unsigned char* src, unsigned pixels,
                                    unsigned channels, unsigned* work) {
    using namespace gsc_pal;
    if (!shape(pixels, channels) || (blockDim.x & 31)) {
        if (!blockIdx.x && !threadIdx.x) atomicExch(work + 1, 2u);
        return;
    }
    const u32 lane = threadIdx.x & 31u;
    const u32 start = blockIdx.x * blockDim.x + (threadIdx.x & ~31u);
    for (u32 base = start; base < pixels; base += gridDim.x * blockDim.x) {
        const u32 stopped = lane ? 0u : atomicAdd(work + 1, 0u);
        if (__shfl_sync(full, stopped, 0)) return;
        const u32 i = base + lane;
        const u32 key = i < pixels ? color(src, i, channels) : 0;
        const u32 group = __match_any_sync(full, key);
        if (i < pixels && lane == u32(__ffs(group) - 1)) insert(work, key);
    }
}

extern "C" __global__ void pal_finish(unsigned* work, unsigned pixels) {
    using namespace gsc_pal;
    if (blockIdx.x) return;
    const u32 t = threadIdx.x, count = work[0];
    __syncthreads();
    if (blockDim.x != 256 || !pixels || pixels > maxPixels || !count || count > pixels || count > 256) {
        if (!t) {
            if (!work[1]) work[1] = count > 256 ? 1 : 2;
            work[0] = work[2] = work[3] = 0;
        }
        return;
    }
    if (work[1]) return;
    const u64* table = reinterpret_cast<const u64*>(work + tableOffset);
    __shared__ u64 keys[slots];
    #pragma unroll
    for (u32 p = t; p < slots; p += 256) {
        const u64 k = table[p];
        keys[p] = k ? u64(rankColor(u32(k))) : (1ull << 32);
    }
    __syncthreads();
    for (u32 k = 2; k <= slots; k <<= 1) {
        for (u32 d = k >> 1; d; d >>= 1) {
            const u32 i = (t << 1) - (t & (d - 1));
            const u64 a = keys[i], b = keys[i + d];
            if ((a > b) != bool(i & k)) {
                keys[i] = b;
                keys[i + d] = a;
            }
            __syncthreads();
        }
    }
    if (t < count) {
        const u32 key = fromRank(u32(keys[t]));
        const u32 pos = lookup(work, key);
        if (pos >= slots) { atomicExch(work + 1, 2u); return; }
        work[4 + t] = key;
        work[indexOffset + pos] = t;
    }
    if (!t) {
        work[2] = depth(count);
        work[3] = packedBytes(pixels, work[2]);
    }
}

extern "C" __global__ void pal_map(const unsigned char* src, unsigned pixels,
                                   unsigned channels, const unsigned* work,
                                   unsigned char* index) {
    using namespace gsc_pal;
    if (!shape(pixels, channels) || work[1] || !work[0] || work[0] > 256) return;
    for (u32 i = blockIdx.x * blockDim.x + threadIdx.x; i < pixels; i += blockDim.x * gridDim.x) {
        const u32 pos = lookup(work, color(src, i, channels));
        index[i] = pos < slots ? u8(work[indexOffset + pos]) : 0;
    }
}

// Indices are packed least-significant bits first. The final unused bits
// are always zero. A one-color palette has no packed index bytes.
extern "C" __global__ void pal_pack(const unsigned char* index, unsigned pixels,
                                    unsigned bits, unsigned char* packed) {
    using namespace gsc_pal;
    if (!pixels || pixels > maxPixels || (bits != 1 && bits != 2 && bits != 4 && bits != 8)) return;
    const u32 n = packedBytes(pixels, bits), group = 8 / bits;
    for (u32 j = blockIdx.x * blockDim.x + threadIdx.x; j < n; j += gridDim.x * blockDim.x) {
        u32 x = 0;
        for (u32 i = 0; i < group && j * group + i < pixels; ++i)
            x |= u32(index[j * group + i]) << (i * bits);
        packed[j] = u8(x);
    }
}

// Trusted-buffer helper. For file inputs use pal_restore, which also checks
// the compact length and the unused high bits.
extern "C" __global__ void pal_unpack(const unsigned char* packed, unsigned pixels,
                                      unsigned bits, unsigned char* index) {
    using namespace gsc_pal;
    if (!pixels || pixels > maxPixels ||
        (bits && bits != 1 && bits != 2 && bits != 4 && bits != 8)) return;
    for (u32 i = blockIdx.x * blockDim.x + threadIdx.x; i < pixels; i += gridDim.x * blockDim.x)
        index[i] = unpack(packed, i, bits);
}

// The caller checks actual buffer lengths before launch. Palette is count
// aligned u32 words. Error starts at zero; discard all output if nonzero.
extern "C" __global__ void pal_expand(const unsigned char* index, unsigned pixels,
                                      unsigned channels, const unsigned* palette,
                                      unsigned count, unsigned char* dst, unsigned* error) {
    gsc_pal::expand<false>(index, pixels, pixels, channels, palette, count, 8, dst, error);
}

extern "C" __global__ void pal_restore(const unsigned char* packed, unsigned length,
                                       unsigned pixels, unsigned channels, const unsigned* palette,
                                       unsigned count, unsigned bits, unsigned char* dst, unsigned* error) {
    gsc_pal::expand<true>(packed, length, pixels, channels, palette, count, bits, dst, error);
}
