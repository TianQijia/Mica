// GSC1 tiled colour transform and inverse.
// Launch ceil(width/64)*ceil(rows/64) 1D blocks, each a whole number of
// SIMD groups (128 or 256 threads). Source and destination must be disjoint and
// have rows*stride bytes each. The caller validates both buffer lengths.
namespace gsc_img {
using u8 = uchar;
using u32 = uint;
constant constexpr u32 side = 64, area = 4096;
constant constexpr u32 mask = 0xffffffffu;

inline u32 addBytes(u32 a,u32 b) {return as_type<uint>(as_type<uchar4>(a)+as_type<uchar4>(b));}
inline u32 subBytes(u32 a,u32 b) {return as_type<uint>(as_type<uchar4>(a)-as_type<uchar4>(b));}

struct Tile {
    u32 x, y, w, h;
    u32 base, plane;
};

// A full group of four adjacent tiles has one 16 KiB range per component.
// Group the complete tiles first so that partial right edges cannot misalign
// the remaining groups. Unpadded tails precede the row-padding byte stream.
inline bool locate(u32 gid, u32 groupSize, thread Tile& t, u32 width, u32 rows,
                                       u32 stride, u32 channels) {
    if (!width || !rows || width > 32768 || rows > 32768 ||
        (channels != 3 && channels != 4) || stride < width * channels ||
        rows > mask / stride || (groupSize & 31)) return false;
    const u32 nx = (width + 63) >> 6, ny = (rows + 63) >> 6;
    if (gid >= nx * ny) return false;
    t.x = (gid % nx) * side;
    t.y = (gid / nx) * side;
    t.w = min(side, width - t.x);
    t.h = min(side, rows - t.y);
    const u32 complete = (width >> 6) * (rows >> 6);
    if (t.h == side && t.w == side) {
        const u32 id = (t.y >> 6) * (width >> 6) + (t.x >> 6);
        const u32 first = id & ~3u;
        t.base = (first * channels + (id & 3)) * area;
        t.plane = min(4u, complete - first) * area;
    } else {
        const u32 pixels = t.h < side ? t.y * width + t.x * t.h
                                      : complete * area + t.y * t.w;
        t.base = pixels * channels;
        t.plane = t.h * t.w;
    }
    return true;
}

template<bool inverse>
inline void copyPadding(u32 tid, u32 groupSize, thread const Tile& t, device const u8* src, device u8* out,
                                            u32 width, u32 rows, u32 stride, u32 channels) {
    const u32 rowBytes = width * channels, pad = stride - rowBytes;
    if (!pad || t.x + t.w != width) return;
    for (u32 i = tid; i < t.h * pad; i += groupSize) {
        const u32 raw = (t.y + i / pad) * stride + rowBytes + i % pad;
        const u32 tail = rowBytes * rows + t.y * pad + i;
        if constexpr (inverse) out[raw] = src[tail];
        else out[tail] = src[raw];
    }
}

// Keep all four bytes, including the hidden RGB of fully transparent pixels.
// Store G, C0-G, C2-G and the original fourth channel. No row reorientation.
inline u32 decorrelate(device const u8* p, u32 n) {
    const u32 g = p[1];
    return g | (((u32(p[0]) - g) & 255) << 8) | (((u32(p[2]) - g) & 255) << 16) |
           (n == 4 ? u32(p[3]) << 24 : 0);
}
inline void restoreColor(device u8* p, u32 value, u32 n) {
    p[0] = u8((value >> 8) + value);
    p[1] = u8(value);
    p[2] = u8((value >> 16) + value);
    if (n == 4) p[3] = u8(value >> 24);
}
inline u32 readPlanes(device const u8* p, u32 plane, u32 n) {
    return u32(p[0]) | (u32(p[plane]) << 8) | (u32(p[2 * plane]) << 16) |
           (n == 4 ? u32(p[3 * plane]) << 24 : 0);
}
inline void writePlanes(device u8* p, u32 plane, u32 n, u32 value) {
    p[0] = u8(value);
    p[plane] = u8(value >> 8);
    p[2 * plane] = u8(value >> 16);
    if (n == 4) p[3 * plane] = u8(value >> 24);
}

// Two half-rows are scanned in parallel. All lanes participate, even in
// partial tiles. Each byte lane accumulates independently modulo 256.
inline void prefix64(thread u32& lo, thread u32& hi, u32 lane) {
    #pragma unroll
    for (u32 d = 1; d < 32; d <<= 1) {
        const u32 a = simd_shuffle_up(lo, d);
        const u32 b = simd_shuffle_up(hi, d);
        if (lane >= d) {
            lo = addBytes(lo, a);
            hi = addBytes(hi, b);
        }
    }
    hi = addBytes(hi, simd_shuffle(lo, 31));
}
} // namespace gsc_img

struct img_forwardArgs {
    device const uchar* src;
    device uchar* out;
    alignas(8) uint width;
    alignas(8) uint rows;
    alignas(8) uint stride;
    alignas(8) uint channels;
};
GSC_KERNEL(img_forward) {
    auto [src, out, width, rows, stride, channels] = args;
    using namespace gsc_img;
    Tile t;
    if (!locate(gid, groupSize, t, width, rows, stride, channels)) return;
    copyPadding<false>(tid, groupSize, t, src, out, width, rows, stride, channels);
    threadgroup u32 colors[64][65];
    for (u32 i = tid; i < t.h * side; i += groupSize) {
        const u32 y = i >> 6, x = i & 63;
        if (x < t.w)
            colors[y][x] = decorrelate(src + (t.y + y) * stride + (t.x + x) * channels, channels);
    }
    syncGroup();
    for (u32 i = tid; i < t.h * side; i += groupSize) {
        const u32 y = i >> 6, x = i & 63;
        if (x >= t.w) continue;
        const u32 l = x ? colors[y][x - 1] : 0;
        const u32 u = y ? colors[y - 1][x] : 0;
        const u32 ul = x && y ? colors[y - 1][x - 1] : 0;
        const u32 d = subBytes(addBytes(colors[y][x], ul), addBytes(l, u));
        writePlanes(out + t.base + y * t.w + x, t.plane, channels, d);
    }
}

struct img_inverseArgs {
    device const uchar* src;
    device uchar* out;
    alignas(8) uint width;
    alignas(8) uint rows;
    alignas(8) uint stride;
    alignas(8) uint channels;
};
GSC_KERNEL(img_inverse) {
    auto [src, out, width, rows, stride, channels] = args;
    using namespace gsc_img;
    Tile t;
    if (!locate(gid, groupSize, t, width, rows, stride, channels)) return;
    copyPadding<true>(tid, groupSize, t, src, out, width, rows, stride, channels);
    threadgroup u32 colors[64][65];
    const u32 lane = tid & 31, warp = tid >> 5, warps = groupSize >> 5;
    for (u32 y = warp; y < side; y += warps) {
        const u32 pos = t.base + y * t.w + lane;
        u32 lo = (y < t.h && lane < t.w) ? readPlanes(src + pos, t.plane, channels) : 0;
        u32 hi = (y < t.h && lane + 32 < t.w) ? readPlanes(src + pos + 32, t.plane, channels) : 0;
        prefix64(lo, hi, lane);
        colors[y][lane] = lo;
        colors[y][lane + 32] = hi;
    }
    syncGroup();
    for (u32 x = warp; x < t.w; x += warps) {
        u32 lo = colors[lane][x], hi = colors[lane + 32][x];
        prefix64(lo, hi, lane);
        colors[lane][x] = lo;
        colors[lane + 32][x] = hi;
    }
    syncGroup();
    for (u32 i = tid; i < t.h * side; i += groupSize) {
        const u32 y = i >> 6, x = i & 63;
        if (x < t.w)
            restoreColor(out + (t.y + y) * stride + (t.x + x) * channels, colors[y][x], channels);
    }
}
