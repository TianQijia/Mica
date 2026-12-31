// GSC1 block placement and CRC-32/ISO-HDLC. Pointers and all sizes, including
// the prefix table and the two checksums, stay on the device.
namespace gsc_frame {
using U = uint;
using B = uchar;
constant constexpr U mask = 0xffffffffu;
constant constexpr U page = gsc_layout::chunkBytes;
constant constexpr U head = gsc_layout::headerBytes;
constant constexpr U code = gsc_layout::magic;

// x^0 is the high bit in the reflected representation.
inline U product(U a, U b) {
    U out = 0;
    for (U bit = 1u << 31; bit; bit >>= 1) {
        if (a & bit) out ^= b;
        b = (b >> 1) ^ ((0u - (b & 1u)) & 0xedb88320u);
    }
    return out;
}

// One Kiword per power of two. Table k advances a CRC by 2^k bytes.
// The k=2 table also processes four adjacent bytes in a single step.
struct gsc_crc_tableArgs {
    device U* table;
};
GSC_KERNEL(gsc_crc_table) {
    auto [table] = args;
    U id = gid * groupSize + tid;
    if (id >= 1024) return;
    U op = 1u << 23;
    for (U k = 0; k < 32; ++k) {
        table[k * 1024 + id] = product(op, (id & 255) << ((id >> 8) * 8));
        op = product(op, op);
    }
}

inline U step(U v, device const U* t) {
    return t[v & 255] ^ t[256 + ((v >> 8) & 255)] ^
           t[512 + ((v >> 16) & 255)] ^ t[768 + (v >> 24)];
}
inline U shift(U v, U n, device const U* t) {
    while (n) {
        U bit = firstSet(n) - 1;
        v = step(v, t + bit * 1024);
        n &= n - 1;
    }
    return v;
}
inline U load(device const B* p) {
    return as_type<uint>(*reinterpret_cast<device const packed_uchar4*>(p));
}
inline void put(device B* p, U value) {
    for (U i = 0; i < 4; ++i) p[i] = B(value >> (8 * i));
}
inline U crc(device const B* p, U n, device const U* table) {
    U v = mask;
    // The two words contribute at displacements 8 and 4, respectively.
    // Their table lookups are independent.
    while (n >= 8) {
        v = step(v ^ load(p), table + 3072) ^ step(load(p + 4), table + 2048);
        n -= 8;
        p += 8;
    }
    while (n >= 4) {
        v = step(v ^ load(p), table + 2048);
        n -= 4;
        p += 4;
    }
    while (n--) v = (v >> 8) ^ table[(v ^ *p++) & 255];
    return v ^ mask;
}
inline U reduce(U x,threadgroup U* partial, U tid) {
    U i = tid, lane = i & 31;
    for (U d = 16; d; d >>= 1) x ^= simd_shuffle_xor(x, d);
    if (!lane) partial[i >> 5] = x;
    syncGroup();
    if (i >= 32) return 0;
    x = i < 8 ? partial[i] : 0;
    for (U d = 4; d; d >>= 1) x ^= simd_shuffle_xor(x, d);
    return x;
}

// Each threadgroup handles 16 KiB. The last one can end at any byte.
// For encoding, a non-null dynamicSize points to the device's packet size
// (including its four-byte trailer). No host copy is needed to schedule CRCs.
struct gsc_crcArgs {
    device const B* src;
    alignas(8) U limit;
    device const U* dynamicSize;
    device const U* table;
    device U* sums;
};
GSC_KERNEL(gsc_crc) {
    auto [src, limit, dynamicSize, table, sums] = args;
    U n = dynamicSize ? min(limit, *dynamicSize - 4) : limit;
    U base = gid * page;
    if (base >= n) return;
    U begin = base + tid * 64;
    U end = min(n, begin + 64);
    U v = 0;
    if (begin < end) {
        v = crc(src + begin, end - begin, table);
        v = shift(v, min(n, base + page) - end, table);
    }
    threadgroup U partial[8];
    U out = reduce(v, partial, tid);
    if (!tid) sums[gid] = out;
}

struct gsc_crc_finishArgs {
    alignas(8) U limit;
    device const U* dynamicSize;
    device const U* table;
    device const U* sums;
    device B* dest;
    device U* error;
};
GSC_KERNEL(gsc_crc_finish) {
    auto [limit, dynamicSize, table, sums, dest, error] = args;
    U n = dynamicSize ? min(limit, *dynamicSize - 4) : limit;
    U v = 0;
    for (U i = tid; i * page < n; i += 256)
        v ^= shift(sums[i], n - min(n, (i + 1) * page), table);
    threadgroup U partial[8];
    U output = reduce(v, partial, tid);
    if (!tid) {
        device B* p = dest + (dynamicSize ? n : 0);
        if (error) {
            if (load(p) != output) setBits(error, 2u);
        } else put(p, output);
    }
}

// The prefix scan is bounded by the number of chunks in one batch. A
// single threadgroup scans repeated groups of 256 and adds the previous group sum.
struct gsc_scanArgs {
    device U* frame;
    device const U* sizes;
    alignas(8) U blocks;
    alignas(8) U raw;
    alignas(8) U mode;
    alignas(8) U width;
    alignas(8) U height;
    alignas(8) U stride;
    alignas(8) U channels;
    alignas(8) U aux;
    device U* total;
};
GSC_KERNEL(gsc_scan) {
    auto [frame, sizes, blocks, raw, mode, width, height, stride, channels, aux, total] = args;
    U t = tid;
    if (mode == gsc_layout::predictive || mode == gsc_layout::regression)
        aux = total[1] + (mode == gsc_layout::regression ? gsc_layout::coefficientBytes : 0);
    if (mode==gsc_layout::indexed && !aux) {
        aux=total[1]*8;
        if (total[1]==1) { mode=gsc_layout::palette; blocks=0; aux=4; }
    }
    device U* offsets = frame + head / 4 + aux / 4;
    threadgroup U sums[8];
    U carry = 0;
    for (U i = 0; i < blocks; i += 256) {
        U v = i + t < blocks ? sizes[i + t] : 0;
        U x = v;
        for (U d = 1; d < 32; d *= 2) {
            U y = simd_shuffle_up(x, d);
            if ((t & 31) >= d) x += y;
        }
        if ((t & 31) == 31) sums[t / 32] = x;
        syncGroup();
        U before = carry;
        #pragma unroll
        for (U j = 0; j < 8; ++j) {
            if (j < t / 32) before += sums[j];
            carry += sums[j];
        }
        if (i + t < blocks) offsets[i + t] = before + x - v;
        syncGroup();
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
struct gsc_compactArgs {
    device const B* slots;
    alignas(8) U pitch;
    device const U* offsets;
    device B* payload;
};
GSC_KERNEL(gsc_compact) {
    auto [slots, pitch, offsets, payload] = args;
    U i = gid;
    U a = offsets[i], n = offsets[i + 1] - a;
    for (U j = tid; j < n; j += groupSize)
        payload[a + j] = slots[i * pitch + j];
}
}
