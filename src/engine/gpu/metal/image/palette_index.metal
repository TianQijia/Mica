// GSC1 palette discovery, ordering and expansion.
// Launch 1D blocks of 256 threads. pal_finish is exactly one block. All other
// kernels use a grid-stride loop; min(256, ceil(pixels/256)) blocks suffice.
// Begin with a zeroed 8192-byte work buffer, aligned to an 8-byte boundary.
namespace gsc_pal {
using u8 = uchar;
using u32 = uint;
using u64 = ulong;
constant constexpr u32 maxPixels = 1u << 28;
constant constexpr u32 full = 0xffffffffu;
constant constexpr u32 slots = 512, tableOffset = 264, indexOffset = tableOffset + 2 * slots;
// Header is count, status (0 success, 1 too many colors, 2 invalid), bit
// depth, compact byte count, then count little-endian RGBA color words.
// A 3-channel input has an implicit fourth byte of 255. A 4-channel input
// is preserved literally, including RGB under zero alpha.
inline u32 color(device const u8* src, u32 p, u32 channels) {
    device const u8* q = src + p * channels;
    return u32(q[0]) | (u32(q[1]) << 8) | (u32(q[2]) << 16) |
           (channels == 4 ? u32(q[3]) << 24 : 0xff000000u);
}
inline u32 bucket(u32 key) {
    key ^= key >> 16;
    key *= 0x9e3779b1u;
    key ^= key >> 15;
    return key & (slots - 1);
}
// Sort lexicographically by G, C0, C2, A; independent of Metal scheduling.
inline u32 rankColor(u32 key) { return as_type<uint>(as_type<uchar4>(key).wzxy); }
inline u32 fromRank(u32 r) { return as_type<uint>(as_type<uchar4>(r).zwyx); }
inline u32 depth(u32 count) {
    return count <= 1 ? 0 : count <= 2 ? 1 : count <= 4 ? 2 : count <= 16 ? 4 : 8;
}
inline bool shape(u32 pixels, u32 channels) {
    return pixels && pixels <= maxPixels && (channels == 3 || channels == 4);
}
inline u32 packedBytes(u32 pixels, u32 bits) {
    return (pixels * bits + 7) >> 3;
}
inline void insert(device u32* work, u32 key) {
    // Zero is a valid transparent pixel. Reserve the final slot for
    // that one colour so the open-addressed table needs only 32-bit CAS.
    const u32 entry = key ? key : 1u;
    const u32 start = bucket(key);
    for (u32 d = 0; d < slots; ++d) {
        u32 pos = key ? (start+d) % (slots-1) : slots-1;
        auto cell = work + tableOffset + pos;
        u32 prior = metal::atomic_load_explicit((device atomic_uint*)cell, memory_order_relaxed);
        if (!prior) prior = compareWord(cell, 0u, entry);
        if (prior == entry) return;
        if (!prior) {
            if (addWord(work, 1u) >= 256u) exchangeWord(work + 1, 1u);
            return;
        }
        if ((d & 7) == 7 && addWord(work + 1, 0u)) return;
    }
    exchangeWord(work + 1, 1u);
}
inline u32 lookup(device const u32* work, u32 key) {
    if (!key) return slots-1;
    const u32 start = bucket(key);
    for (u32 d = 0; d < slots; ++d) {
        const u32 pos = (start+d) % (slots-1);
        if (work[tableOffset+pos] == key) return pos;
        if (!work[tableOffset+pos]) break;
    }
    return slots;
}
inline u8 unpack(device const u8* packed, u32 pixel, u32 bits) {
    if (!bits) return 0;
    const u32 bit = pixel * bits;
    return u8((u32(packed[bit >> 3]) >> (bit & 7)) & ((1u << bits) - 1));
}

template<bool compact>
inline void expand(u32 gid, u32 tid, u32 groupSize, u32 groupCount, device const u8* src, u32 length, u32 pixels, u32 channels,
                                       device const u32* palette, u32 count, u32 bits,
                                       device u8* dst, device u32* error) {
    const u32 i = gid * groupSize + tid;
    if (!shape(pixels, channels) || count == 0 || count > 256 || count > pixels ||
        (compact && bits != depth(count)) || length != packedBytes(pixels, bits)) {
        if (!i) setBits(error, 1u);
        return;
    }
    const u32 step = groupSize * groupCount;
    for (u32 j = i; j < count; j += step) {
        const u32 key = palette[j];
        if ((channels == 3 && (key >> 24) != 255) ||
            (j && rankColor(palette[j - 1]) >= rankColor(key))) setBits(error, 1u);
    }
    if constexpr (compact) {
        const u32 used = (pixels * bits) & 7;
        if (!i && used && (src[length - 1] >> used)) setBits(error, 1u);
    }
    for (u32 j = i; j < pixels; j += step) {
        const u32 idx = compact ? unpack(src, j, bits) : src[j];
        if (idx >= count) {
            setBits(error, 1u);
            continue;
        }
        const u32 key = palette[idx];
        device u8* q = dst + channels * j;
        q[0] = u8(key);
        q[1] = u8(key >> 8);
        q[2] = u8(key >> 16);
        if (channels == 4) q[3] = u8(key >> 24);
    }
}
} // namespace gsc_pal

struct pal_findArgs {
    device const uchar* src;
    alignas(8) uint pixels;
    alignas(8) uint channels;
    device uint* work;
};
GSC_KERNEL(pal_find) {
    auto [src, pixels, channels, work] = args;
    using namespace gsc_pal;
    if (!shape(pixels, channels) || (groupSize & 31)) {
        if (!gid && !tid) exchangeWord(work + 1, 2u);
        return;
    }
    // A local occupancy count is a lower bound on the number of colours.
    // Drop photographic candidates before thousands of simultaneous inserts
    // can compete for the last few slots in the global dictionary.
    threadgroup atomic_uint seen[16];
    if (tid < 16) metal::atomic_store_explicit(seen+tid,0u,memory_order_relaxed);
    syncGroup();
    const u32 lane = tid & 31u;
    const u32 start = gid * groupSize + (tid & ~31u);
    const u32 step = groupCount * groupSize;
    for (u32 j=0;j<4;j++) {
        u32 i=gid*groupSize+tid+j*step;
        if (i<pixels) {
            u32 hash=bucket(color(src,i,channels));
            metal::atomic_fetch_or_explicit(seen+(hash>>5),1u<<(hash&31),memory_order_relaxed);
        }
    }
    syncGroup();
    if (tid<32) {
        uint n=metal::simd_sum(tid<16 ? popcount(metal::atomic_load_explicit(seen+tid,memory_order_relaxed)) : 0u);
        if (n>256 && !tid) exchangeWord(work+1,1u);
    }
    syncGroup();
    for (u32 base = start; base < pixels; base += step) {
        const u32 stopped = lane ? 0u : metal::atomic_load_explicit((device atomic_uint*)(work+1),memory_order_relaxed);
        if (simd_shuffle(stopped, 0)) return;
        const u32 i = base + lane;
        const u32 key = i < pixels ? color(src, i, channels) : 0;
        const u32 prev = simd_shuffle_up(key,1);
        if (i < pixels && (!lane || key!=prev)) insert(work, key);
    }
}

struct pal_finishArgs {
    device uint* work;
    alignas(8) uint pixels;
};
GSC_KERNEL(pal_finish) {
    auto [work, pixels] = args;
    using namespace gsc_pal;
    if (gid) return;
    const u32 t = tid, count = work[0];
    syncGroup();
    if (groupSize != 256 || !pixels || pixels > maxPixels || !count || count > pixels || count > 256) {
        if (!t) {
            if (!work[1]) work[1] = count > 256 ? 1 : 2;
            work[0] = work[2] = work[3] = 0;
        }
        return;
    }
    if (work[1]) return;
    threadgroup u64 keys[slots];
    #pragma unroll
    for (u32 p = t; p < slots; p += 256) {
        const u32 k = work[tableOffset+p];
        keys[p] = k ? u64(rankColor(p == slots-1 ? 0 : k)) : (1ull << 32);
    }
    syncGroup();
    for (u32 k = 2; k <= slots; k <<= 1) {
        for (u32 d = k >> 1; d; d >>= 1) {
            const u32 i = (t << 1) - (t & (d - 1));
            const u64 a = keys[i], b = keys[i + d];
            if ((a > b) != bool(i & k)) {
                keys[i] = b;
                keys[i + d] = a;
            }
            syncGroup();
        }
    }
    if (t < count) {
        const u32 key = fromRank(u32(keys[t]));
        const u32 pos = lookup(work, key);
        if (pos >= slots) { exchangeWord(work + 1, 2u); return; }
        work[4 + t] = key;
        work[indexOffset + pos] = t;
    }
    if (!t) {
        work[2] = depth(count);
        work[3] = packedBytes(pixels, work[2]);
    }
}

struct pal_mapArgs {
    device const uchar* src;
    alignas(8) uint pixels;
    alignas(8) uint channels;
    device const uint* work;
    device uchar* index;
};
GSC_KERNEL(pal_map) {
    auto [src, pixels, channels, work, index] = args;
    using namespace gsc_pal;
    if (!shape(pixels, channels) || work[1] || work[0] < 2 || work[0] > 256) return;
    for (u32 i = gid * groupSize + tid; i < pixels; i += groupSize * groupCount) {
        const u32 pos = lookup(work, color(src, i, channels));
        index[i] = pos < slots ? u8(work[indexOffset + pos]) : 0;
    }
}

// Indices are packed least-significant bits first. The final unused bits
// are always zero. A one-color palette has no packed index bytes.
struct pal_packArgs {
    device const uchar* index;
    alignas(8) uint pixels;
    alignas(8) uint bits;
    device uchar* packed;
};
GSC_KERNEL(pal_pack) {
    auto [index, pixels, bits, packed] = args;
    using namespace gsc_pal;
    if (!pixels || pixels > maxPixels || (bits != 1 && bits != 2 && bits != 4 && bits != 8)) return;
    const u32 n = packedBytes(pixels, bits), group = 8 / bits;
    for (u32 j = gid * groupSize + tid; j < n; j += groupCount * groupSize) {
        u32 x = 0;
        for (u32 i = 0; i < group && j * group + i < pixels; ++i)
            x |= u32(index[j * group + i]) << (i * bits);
        packed[j] = u8(x);
    }
}

// Trusted-buffer helper. For file inputs use pal_restore, which also checks
// the compact length and the unused high bits.
struct pal_unpackArgs {
    device const uchar* packed;
    alignas(8) uint pixels;
    alignas(8) uint bits;
    device uchar* index;
};
GSC_KERNEL(pal_unpack) {
    auto [packed, pixels, bits, index] = args;
    using namespace gsc_pal;
    if (!pixels || pixels > maxPixels ||
        (bits && bits != 1 && bits != 2 && bits != 4 && bits != 8)) return;
    for (u32 i = gid * groupSize + tid; i < pixels; i += groupCount * groupSize)
        index[i] = unpack(packed, i, bits);
}

// The caller checks actual buffer lengths before launch. Palette is count
// aligned u32 words. Error starts at zero; discard all output if nonzero.
struct pal_expandArgs {
    device const uchar* index;
    alignas(8) uint pixels;
    alignas(8) uint channels;
    device const uint* palette;
    alignas(8) uint count;
    device uchar* dst;
    device uint* error;
};
GSC_KERNEL(pal_expand) {
    auto [index, pixels, channels, palette, count, dst, error] = args;
    gsc_pal::expand<false>(gid,tid,groupSize,groupCount,index, pixels, pixels, channels, palette, count, 8, dst, error);
}

struct pal_restoreArgs {
    device const uchar* packed;
    alignas(8) uint length;
    alignas(8) uint pixels;
    alignas(8) uint channels;
    device const uint* palette;
    alignas(8) uint count;
    alignas(8) uint bits;
    device uchar* dst;
    device uint* error;
};
GSC_KERNEL(pal_restore) {
    auto [packed, length, pixels, channels, palette, count, bits, dst, error] = args;
    gsc_pal::expand<true>(gid,tid,groupSize,groupCount,packed, length, pixels, channels, palette, count, bits, dst, error);
}
