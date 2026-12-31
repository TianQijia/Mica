#pragma once
// GSC1 byte-frame slice sizes, delta representation and rANS frequencies.
// The native kernels choose how to schedule lanes and access their tables.
namespace gsc_bytes {
using Byte = unsigned char;
using Word = unsigned;
GSC_CONST Word full = 0xffffffffu, slice = gsc_layout::chunkBytes / 4, chunk = 4 * slice;
GSC_CONST Word threads = 128, stride = chunk + 4;

GSC_FN Word part(Word n, Word offset, Word cap) {
    return n <= offset ? 0u : (n - offset < cap ? n - offset : cap);
}
// Compacted payloads have byte alignment, including all slice starts.
GSC_FN Word read16(GSC_GLOBAL const Byte* p) {
    return Word(p[0]) | (Word(p[1]) << 8);
}
GSC_FN Word read32(GSC_GLOBAL const Byte* p) {
    return read16(p) | (read16(p + 2) << 16);
}
template<class Ptr> GSC_FN void put16(Ptr p, Word x) {
    p[0] = Byte(x);
    p[1] = Byte(x >> 8);
}
} // namespace gsc_bytes

namespace gsc_lz {
using namespace gsc_bytes;
GSC_CONST Word header = 9, bins = 2048;
GSC_FN Word low(Word n) {
    return n >= 32 ? full : (1u << n) - 1;
}
struct Plan {
    Word tokens, body, extra;
    GSC_FN Word flags() const { return (tokens + 31) / 32 * 4; }
    GSC_FN Word size() const { return 4 + flags() + body + extra; }
};

using Wide = gsc_math::Wide;
struct Numeric {
    Word width, bits, size;
    Wide step;
};
GSC_FN Wide getInt(GSC_GLOBAL const Byte* p, Word w) {
    if (w == 1) return p[0];
    if (w == 2) return read16(p);
    Wide v = read32(p);
    return w == 4 ? v : v | (Wide(read32(p + 4)) << 32);
}
GSC_FN void putInt(GSC_GLOBAL Byte* p, Wide v, Word w) {
    if (w == 1) { *p = Byte(v); return; }
    put16(p, Word(v));
    if (w > 2) put16(p + 2, Word(v >> 16));
    if (w == 8) { put16(p + 4, Word(v >> 32)); put16(p + 6, Word(v >> 48)); }
}
GSC_FN Wide zigzag(Wide d, Word w) {
    const Wide mask = ~0ull >> (64 - w * 8);
    const Wide sign = (d & mask) >> (w * 8 - 1);
    return ((d << 1) ^ (0ull - sign)) & mask;
}
GSC_FN Word numericHead(Word bytes, Word w) {
    return 3 + w * (1 + (bytes / w + slice / w - 1) / (slice / w));
}
GSC_FN Word numericSize(Word bytes, Word w, Word bits) {
    return numericHead(bytes, w) + ((bytes / w + 31) / 32) * bits * 4 + bytes % w;
}
} // namespace gsc_lz

namespace gsc_ans {
using namespace gsc_bytes;
GSC_CONST Word bits = 11;
GSC_CONST Word scale = 1u << bits;
GSC_CONST Word lower = 1u << 15;
GSC_CONST Word stateBytes = 32 * 4;
GSC_CONST Word fixedBytes = 1 + 4 * 2 + 32;

GSC_FN Word countBlocks(Word n) {
    return n / chunk + Word(n % chunk != 0);
}
GSC_FN void put32(GSC_GLOBAL Byte* p, Word x) {
    put16(p, x);
    put16(p + 2, x >> 16);
}

GSC_FN Word weight(Word c, Word floorCount) {
    return (Word(c != 0) << 16) | (c > floorCount ? c - floorCount : 0u);
}
GSC_FN Word cumulative(Word prefix, Word total) {
    return (prefix >> 16) + ((prefix & 65535) * (scale - (total >> 16))) / (total & 65535);
}
} // namespace gsc_ans
