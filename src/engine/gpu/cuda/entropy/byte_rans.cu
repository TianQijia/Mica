// GSC byte entropy stage. Compiled as a single CUDA C++17 translation unit.
// Each 128-thread CTA owns one 16 KiB block. No CUDA SDK headers are needed.
namespace gsc_ans {
using Byte = unsigned char;
using Word = unsigned int;
constexpr Word threads = 128;
constexpr Word slice = gsc_layout::chunkBytes / 4;
constexpr Word chunk = 4 * slice;
constexpr Word stride = chunk + 4;
constexpr Word full = 0xffffffffu;
constexpr Word bits = 11;
constexpr Word scale = 1u << bits;
constexpr Word lower = 1u << 15;
constexpr Word stateBytes = 32 * 4;
constexpr Word fixedBytes = 1 + 4 * 2 + 32;

__device__ __forceinline__ Word countBlocks(Word n) {
    return n / chunk + Word(n % chunk != 0);
}
__device__ __forceinline__ Word part(Word n, Word offset, Word cap) {
    return n <= offset ? 0u : (n - offset < cap ? n - offset : cap);
}
// Compacted payloads have byte alignment, including all slice starts.
__device__ __forceinline__ Word read16(const Byte* p) {
    return Word(p[0]) | (Word(p[1]) << 8);
}
__device__ __forceinline__ Word read32(const Byte* p) {
    return read16(p) | (read16(p + 2) << 16);
}
__device__ __forceinline__ void put16(Byte* p, Word x) {
    p[0] = Byte(x);
    p[1] = Byte(x >> 8);
}
__device__ __forceinline__ void put32(Byte* p, Word x) {
    put16(p, x);
    put16(p + 2, x >> 16);
}
__device__ __forceinline__ Word rank(Word mask, Word lane) {
    return __popc(mask & ((1u << lane) - 1));
}

// Parallel exclusive scan of 256 values. A thread owns bins t and t+128.
// The encoder packs a symbol count and a weight in independent 16-bit halves.
__device__ __forceinline__ Word scan(Word x, Word y, Word* sums,
                                     Word& px, Word& py) {
    const Word lane = threadIdx.x & 31u, warp = threadIdx.x >> 5;
    Word a = x, b = y;
    #pragma unroll
    for (Word d = 1; d < 32; d <<= 1) {
        const Word l = __shfl_up_sync(full, a, d);
        const Word r = __shfl_up_sync(full, b, d);
        if (lane >= d) { a += l; b += r; }
    }
    if (lane == 31) {
        sums[warp] = a;
        sums[warp + 4] = b;
    }
    __syncthreads();
    px = a - x;
    py = b - y;
    Word total = 0;
    #pragma unroll
    for (Word i = 0; i < 8; ++i) {
        const Word v = sums[i];
        if (i < warp) px += v;
        if (i < warp + 4) py += v;
        total += v;
    }
    return total;
}

__device__ __forceinline__ Word weight(Word c, Word floorCount) {
    return (Word(c != 0) << 16) | (c > floorCount ? c - floorCount : 0u);
}
__device__ __forceinline__ Word cumulative(Word prefix, Word total) {
    return (prefix >> 16) + ((prefix & 65535) * (scale - (total >> 16))) / (total & 65535);
}
__device__ __forceinline__ void makeSymbol(Word s, Word prefix, Word value, Word total,
                                          Word* model, Word* inverse) {
    const Word begin = cumulative(prefix, total);
    const Word f = cumulative(prefix + value, total) - begin;
    model[s] = (f << bits) | begin;
    inverse[s] = f ? 0xffffffffu / f : 0;
}
__device__ __forceinline__ Word advance(Word x, Word symbol, Word reciprocal) {
    const Word f = symbol >> bits;
    // x < 2^31. This reciprocal can underestimate the quotient by at most one.
    Word q = __umulhi(x, reciprocal), r = x - q * f;
    if (r >= f) { ++q; r -= f; }
    return (q << bits) + r + (symbol & (scale - 1));
}

// One warp writes groups from the back. Every nonempty ballot reserves a
// consecutive run of 16-bit words, in increasing lane order within that run.
__device__ __forceinline__ Word encodeSlice(const Byte* src, Word n, bool uniform,
                                           const Word* model, const Word* inverse,
                                           unsigned short* temp, Word& state) {
    if (n == 0) return 0;
    if (uniform) return 1;
    if (n <= stateBytes) return n;
    const Word lane = threadIdx.x & 31u;
    Word words = 0;
    for (int base = int((n - 1) & ~31u); base >= 0; base -= 32) {
        const Word pos = Word(base) + lane;
        const bool live = pos < n;
        const Word s = live ? src[pos] : 0;
        const Word m = model[s];
        const Word inv = inverse[s];
        const bool emit = live && state >= ((m >> bits) << (31 - bits));
        const Word mask = __ballot_sync(full, emit);
        words += __popc(mask);
        if (stateBytes + words * 2 >= n) return n;
        if (emit) {
            temp[slice / 2 - words + rank(mask, lane)] = (unsigned short)state;
            state >>= 16;
        }
        if (live) state = advance(state, m, inv);
    }
    return stateBytes + 2 * words;
}

extern "C" __global__ void gsc_encode(const Byte* src, Word n, Byte* slots, Word* sizes) {
    const Word id = blockIdx.x, t = threadIdx.x, warp = t >> 5, lane = t & 31;
    if (id >= countBlocks(n) || blockDim.x != threads) return;
    const Word bytes = part(n, id * chunk, chunk);
    const Word len = part(bytes, warp * slice, slice);
    const Byte* block = src + id * chunk;
    const Byte* input = block + (len ? warp * slice : 0u);
    Byte* output = slots + (unsigned long long)id * stride;
    __shared__ Word hist[4][256];
    __shared__ Word sums[8], lengths[4];
    __shared__ unsigned short temp[4][slice / 2];
    #pragma unroll
    for (Word i = 0; i < 256; i += 32) hist[warp][i + lane] = 0;
    __syncwarp();
    Word diff = 0;
    const Word first = len ? input[0] : 0u;
    for (Word i = 0; i < len; i += 32) {
        const Word s = i + lane < len ? input[i + lane] : 256u;
        const Word peers = __match_any_sync(full, s);
        if (s < 256) {
            diff |= s ^ first;
            if (lane + 1 == Word(__ffs(peers))) atomicAdd(&hist[warp][s], __popc(peers));
        }
    }
    const bool uniform = __all_sync(full, diff == 0);
    __syncthreads();
    Word a = 0, b = 0;
    #pragma unroll
    for (Word j = 0; j < 4; ++j) { a += hist[j][t]; b += hist[j][t + 128]; }
    a = weight(a, bytes >> bits);
    b = weight(b, bytes >> bits);
    Word pa, pb;
    const Word total = scan(a, b, sums, pa, pb);
    const Word symbols = total >> 16;
    if (symbols == 1) {
        if (t == 0) { output[0] = 1; output[1] = block[0]; sizes[id] = 2; }
        return;
    }
    // The scan barrier has retired all histogram reads.
    Word* model = hist[0];
    Word* inverse = hist[1];
    makeSymbol(t, pa, a, total, model, inverse);
    makeSymbol(t + 128, pb, b, total, model, inverse);
    __syncthreads();
    Word state = lower;
    const Word stored = encodeSlice(input, len, uniform, model, inverse, temp[warp], state);
    if (lane == 0) lengths[warp] = stored;
    __syncthreads();
    const Word header = fixedBytes + 2 * symbols;
    Word end = header, start = header;
    #pragma unroll
    for (Word j = 0; j < 4; ++j) {
        if (j < warp) start += lengths[j];
        end += lengths[j];
    }
    if (end > bytes) {
        if (t == 0) { output[0] = 0; sizes[id] = bytes + 1; }
        for (Word i = t; i < bytes; i += threads) output[1 + i] = block[i];
        return;
    }
    if (t == 0) { output[0] = 2; sizes[id] = end; }
    const Word mask0 = __ballot_sync(full, a != 0);
    const Word mask1 = __ballot_sync(full, b != 0);
    if (lane == 0) {
        put16(output + 1 + 2 * warp, stored);
        put32(output + 9 + 4 * warp, mask0);
        put32(output + 25 + 4 * warp, mask1);
    }
    if (a) put16(output + fixedBytes + 2 * (pa >> 16), model[t] >> bits);
    if (b) put16(output + fixedBytes + 2 * (pb >> 16), model[t + 128] >> bits);
    Byte* out = output + start;
    if (stored <= 1 || stored == len) {
        for (Word i = lane; i < stored; i += 32) out[i] = input[i];
    } else {
        put32(out + 4 * lane, state);
        const Word words = (stored - stateBytes) / 2;
        for (Word i = lane; i < words; i += 32)
            put16(out + stateBytes + i * 2, temp[warp][slice / 2 - words + i]);
    }
}

__device__ __forceinline__ void fail(Word* error) {
    if ((threadIdx.x & 31u) == 0) atomicOr(error, 1u);
}
__device__ __forceinline__ void buildLookup(Word* lookup, Word symbol, Word cdf, Word f) {
    const Word item = symbol | (f << 8) | (cdf << (8 + bits));
    const Word lane = threadIdx.x & 31;
    // Share long runs of a frequent symbol among a whole warp.
    Word large = __ballot_sync(full, f > 32);
    if (f <= 32) for (Word i = 0; i < f; ++i) lookup[cdf + i] = item;
    while (large) {
        const Word owner = __ffs(large) - 1;
        const Word start = __shfl_sync(full, cdf, owner);
        const Word count = __shfl_sync(full, f, owner);
        const Word entry = __shfl_sync(full, item, owner);
        for (Word i = lane; i < count; i += 32) lookup[start + i] = entry;
        large &= large - 1;
    }
}
__device__ __forceinline__ void decodeSlice(const Byte* src, Word stored, Word len,
                                           const Word* lookup, Byte* out, Word* error) {
    const Word lane = threadIdx.x & 31;
    if (stored == len || stored == 1) {
        for (Word i = lane; i < len; i += 32) out[i] = src[stored == 1 ? 0u : i];
        return;
    }
    Word state = read32(src + 4 * lane);
    if (__any_sync(full, state < lower || state >= 0x80000000u)) { fail(error); return; }
    Word ptr = stateBytes;
    for (Word base = 0; base < len; base += 32) {
        const bool live = base + lane < len;
        const Word slot = state & (scale - 1);
        const Word entry = lookup[slot];
        const Word freq = (entry >> 8) & (scale - 1);
        const Word cdf = entry >> (8 + bits);
        Word next = freq * (state >> bits) + slot - cdf;
        const bool refill = live && next < lower;
        const Word mask = __ballot_sync(full, refill);
        const Word required = 2 * __popc(mask);
        if (required > stored - ptr) { fail(error); return; }
        if (refill) next = (next << 16) | read16(src + ptr + 2 * rank(mask, lane));
        ptr += required;
        if (live) { state = next; out[base + lane] = Byte(entry); }
    }
    if (__any_sync(full, state != lower) || ptr != stored) fail(error);
}

extern "C" __global__ void gsc_decode(const Byte* payload, Word length, const Word* offsets,
                                      Word n, Byte* dst, Word* error) {
    const Word id = blockIdx.x, t = threadIdx.x, warp = t >> 5, lane = t & 31;
    const Word blocks = countBlocks(n);
    if (id >= blocks) return;
    if (blockDim.x != threads) { if (t == 0) atomicOr(error, 1u); return; }
    const Word bytes = part(n, id * chunk, chunk);
    const Word begin = offsets[id], end = offsets[id + 1];
    if (begin >= end || end > length || end - begin < 2 || end - begin > bytes + 1 ||
        (id == 0 && begin != 0) || (id + 1 == blocks && end != length)) {
        fail(error); return;
    }
    const Byte* block = payload + begin;
    Byte* out = dst + id * chunk;
    const Word size = end - begin, mode = block[0];
    if (mode <= 1) {
        if (size != (mode ? 2u : bytes + 1)) { fail(error); return; }
        for (Word i = t; i < bytes; i += threads) out[i] = block[mode ? 1u : 1 + i];
        return;
    }
#ifdef MICA_GSC_LZ
    if (mode >= 3 && mode <= 5) {
        gsc_lz::decode(block, size, bytes, out, error);
        return;
    }
#endif
    if (mode != 2 || size > bytes || size < fixedBytes) { fail(error); return; }
    __shared__ Word sums[8], lookup[scale];
    Word masks[2], before[2] = {0, 0}, symbols = 0;
    #pragma unroll
    for (Word j = 0; j < 8; ++j) {
        const Word m = read32(block + 9 + 4 * j);
        if (j == warp) { masks[0] = m; before[0] = symbols; }
        if (j == warp + 4) { masks[1] = m; before[1] = symbols; }
        symbols += __popc(m);
    }
    Word totalSize = fixedBytes + 2 * symbols, start = totalSize, stored = 0;
    #pragma unroll
    for (Word j = 0; j < 4; ++j) {
        const Word count = read16(block + 1 + 2 * j);
        if (j == warp) { start = totalSize; stored = count; }
        totalSize += count;
    }
    const Word len = part(bytes, warp * slice, slice);
    const bool valid = stored == len || (len && (stored == 1 ||
                       (stored >= stateBytes && stored < len && (stored & 1) == 0)));
    if (symbols < 2 || totalSize != size || __syncthreads_or(!valid)) {
        fail(error); return;
    }
    const bool hasA = masks[0] & (1u << lane), hasB = masks[1] & (1u << lane);
    const Word indexA = before[0] + rank(masks[0], lane);
    const Word indexB = before[1] + rank(masks[1], lane);
    const Word a = hasA ? read16(block + fixedBytes + 2 * indexA) : 0u;
    const Word b = hasB ? read16(block + fixedBytes + 2 * indexB) : 0u;
    Word pa, pb;
    const Word sum = scan(a, b, sums, pa, pb);
    if (sum != scale || __syncthreads_or((hasA && !a) || (hasB && !b))) {
        fail(error); return;
    }
    buildLookup(lookup, t, pa, a);
    buildLookup(lookup, t + 128, pb, b);
    __syncthreads();
    if (len) decodeSlice(block + start, stored, len, lookup, out + warp * slice, error);
}
} // namespace gsc_ans
