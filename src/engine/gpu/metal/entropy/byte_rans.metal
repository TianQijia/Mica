// GSC1 byte entropy stage. Each 128-thread threadgroup owns one 16 KiB block.
namespace gsc_ans {
inline Word rank(Word mask, Word lane) {
    return popcount(mask & ((1u << lane) - 1));
}

// Parallel exclusive scan of 256 values. A thread owns bins t and t+128.
// The encoder packs a symbol count and a weight in independent 16-bit halves.
inline Word scan(Word tid, Word x, Word y, threadgroup Word* sums,
                                     thread Word& px, thread Word& py) {
    const Word lane = tid & 31u, warp = tid >> 5;
    Word a = x, b = y;
    #pragma unroll
    for (Word d = 1; d < 32; d <<= 1) {
        const Word l = simd_shuffle_up(a, d);
        const Word r = simd_shuffle_up(b, d);
        if (lane >= d) { a += l; b += r; }
    }
    if (lane == 31) {
        sums[warp] = a;
        sums[warp + 4] = b;
    }
    syncGroup();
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

inline void makeSymbol(Word s, Word prefix, Word value, Word total,
                                          threadgroup Word* model) {
    const Word begin = cumulative(prefix, total);
    const Word f = cumulative(prefix + value, total) - begin;
    model[s] = (f << bits) | begin;
}
inline Word advance(Word x, Word symbol) {
    const Word f = symbol >> bits;
    // Use the exact quotient, including the frequency-one case.
    Word q = x / f, r = x - q * f;
    return (q << bits) + r + (symbol & (scale - 1));
}

// One SIMD group writes groups from the back. Every nonempty ballot reserves a
// consecutive run of 16-bit words, in increasing lane order within that run.
inline Word encodeSlice(device const Byte* src, Word n, bool repeated,
                                           threadgroup const Word* model,
                                           threadgroup ushort* temp, thread Word& state) {
    if (n == 0) return 0;
    if (repeated) return 1;
    if (n <= stateBytes) return n;
    const Word lane = laneId();
    Word words = 0;
    for (int base = int((n - 1) & ~31u); base >= 0; base -= 32) {
        const Word pos = Word(base) + lane;
        const bool live = pos < n;
        const Word s = live ? src[pos] : 0;
        const Word m = model[s];
        const bool emit = live && state >= ((m >> bits) << (31 - bits));
        const Word mask = ballot(emit);
        words += popcount(mask);
        if (stateBytes + words * 2 >= n) return n;
        if (emit) {
            temp[slice / 2 - words + rank(mask, lane)] = (ushort)state;
            state >>= 16;
        }
        if (live) state = advance(state, m);
    }
    return stateBytes + 2 * words;
}

struct gsc_encodeArgs {
    device const Byte* src;
    alignas(8) Word n;
    device Byte* slots;
    device Word* sizes;
};
GSC_KERNEL(gsc_encode) {
    auto [src, n, slots, sizes] = args;
    const Word id = gid, t = tid, warp = t >> 5, lane = t & 31;
    if (id >= countBlocks(n) || groupSize != threads) return;
    const Word bytes = part(n, id * chunk, chunk);
    const Word len = part(bytes, warp * slice, slice);
    device const Byte* block = src + id * chunk;
    device const Byte* input = block + (len ? warp * slice : 0u);
    device Byte* output = slots + (ulong)id * stride;
    threadgroup Word hist[4][256];
    threadgroup Word sums[8], lengths[4];
    threadgroup ushort temp[4][slice / 2];
    #pragma unroll
    for (Word i = 0; i < 256; i += 32) hist[warp][i + lane] = 0;
    syncLanes();
    Word diff = 0;
    const Word first = len ? input[0] : 0u;
    for (Word i = 0; i < len; i += 32) {
        const Word s = i + lane < len ? input[i + lane] : 256u;
        const Word peers = peersOf<9>(s);
        if (s < 256) {
            diff |= s ^ first;
            if (lane + 1 == Word(firstSet(peers))) addWord(&hist[warp][s], popcount(peers));
        }
    }
    const bool repeated = simd_all(diff == 0);
    syncGroup();
    Word a = 0, b = 0;
    #pragma unroll
    for (Word j = 0; j < 4; ++j) { a += hist[j][t]; b += hist[j][t + 128]; }
    a = weight(a, bytes >> bits);
    b = weight(b, bytes >> bits);
    Word pa, pb;
    const Word total = scan(tid, a, b, sums, pa, pb);
    const Word symbols = total >> 16;
    if (symbols == 1) {
        if (t == 0) { output[0] = 1; output[1] = block[0]; sizes[id] = 2; }
        return;
    }
    // The scan barrier has retired all histogram reads.
    threadgroup Word* model = hist[0];
    makeSymbol(t, pa, a, total, model);
    makeSymbol(t + 128, pb, b, total, model);
    syncGroup();
    Word state = lower;
    const Word stored = encodeSlice(input, len, repeated, model, temp[warp], state);
    if (lane == 0) lengths[warp] = stored;
    syncGroup();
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
    const Word mask0 = ballot(a != 0);
    const Word mask1 = ballot(b != 0);
    if (lane == 0) {
        put16(output + 1 + 2 * warp, stored);
        put32(output + 9 + 4 * warp, mask0);
        put32(output + 25 + 4 * warp, mask1);
    }
    if (a) put16(output + fixedBytes + 2 * (pa >> 16), model[t] >> bits);
    if (b) put16(output + fixedBytes + 2 * (pb >> 16), model[t + 128] >> bits);
    device Byte* out = output + start;
    if (stored <= 1 || stored == len) {
        for (Word i = lane; i < stored; i += 32) out[i] = input[i];
    } else {
        put32(out + 4 * lane, state);
        const Word words = (stored - stateBytes) / 2;
        for (Word i = lane; i < words; i += 32)
            put16(out + stateBytes + i * 2, temp[warp][slice / 2 - words + i]);
    }
}

inline void fail(device Word* error) {
    if (!laneId()) setBits(error, 1u);
}
inline void buildLookup(threadgroup Word* lookup, Word symbol, Word cdf, Word f) {
    const Word item = symbol | (f << 8) | (cdf << (8 + bits));
    const Word lane = laneId();
    // Share long runs of a frequent symbol among a whole SIMD group.
    Word large = ballot(f > 32);
    if (f <= 32) for (Word i = 0; i < f; ++i) lookup[cdf + i] = item;
    while (large) {
        const Word owner = firstSet(large) - 1;
        const Word start = simd_shuffle(cdf, owner);
        const Word count = simd_shuffle(f, owner);
        const Word entry = simd_shuffle(item, owner);
        for (Word i = lane; i < count; i += 32) lookup[start + i] = entry;
        large &= large - 1;
    }
}
inline void decodeSlice(device const Byte* src, Word stored, Word len,
                                           threadgroup const Word* lookup, device Byte* out, device Word* error) {
    const Word lane = laneId();
    if (stored == len || stored == 1) {
        for (Word i = lane; i < len; i += 32) out[i] = src[stored == 1 ? 0u : i];
        return;
    }
    Word state = read32(src + 4 * lane);
    if (simd_any(state < lower || state >= 0x80000000u)) { fail(error); return; }
    Word ptr = stateBytes;
    for (Word base = 0; base < len; base += 32) {
        const bool live = base + lane < len;
        const Word slot = state & (scale - 1);
        const Word entry = lookup[slot];
        const Word freq = (entry >> 8) & (scale - 1);
        const Word cdf = entry >> (8 + bits);
        Word next = freq * (state >> bits) + slot - cdf;
        const bool refill = live && next < lower;
        const Word mask = ballot(refill);
        const Word required = 2 * popcount(mask);
        if (required > stored - ptr) { fail(error); return; }
        if (refill) next = (next << 16) | read16(src + ptr + 2 * rank(mask, lane));
        ptr += required;
        if (live) { state = next; out[base + lane] = Byte(entry); }
    }
    if (simd_any(state != lower) || ptr != stored) fail(error);
}

struct gsc_decodeArgs {
    device const Byte* payload;
    alignas(8) Word length;
    device const Word* offsets;
    alignas(8) Word n;
    device Byte* dst;
    device Word* error;
};
GSC_KERNEL(gsc_decode) {
    auto [payload, length, offsets, n, dst, error] = args;
    threadgroup uint votes[8];
    const Word id = gid, t = tid, warp = t >> 5, lane = t & 31;
    const Word blocks = countBlocks(n);
    if (id >= blocks) return;
    if (groupSize != threads) { if (t == 0) setBits(error, 1u); return; }
    const Word bytes = part(n, id * chunk, chunk);
    const Word begin = offsets[id], end = offsets[id + 1];
    if (begin >= end || end > length || end - begin < 2 || end - begin > bytes + 1 ||
        (id == 0 && begin != 0) || (id + 1 == blocks && end != length)) {
        fail(error); return;
    }
    device const Byte* block = payload + begin;
    device Byte* out = dst + id * chunk;
    const Word size = end - begin, mode = block[0];
    if (mode <= 1) {
        if (size != (mode ? 2u : bytes + 1)) { fail(error); return; }
        for (Word i = t; i < bytes; i += threads) out[i] = block[mode ? 1u : 1 + i];
        return;
    }
#ifdef MICA_GSC_LZ
    if (mode >= 3 && mode <= 5) {
        gsc_lz::decode(tid,block, size, bytes, out, error);
        return;
    }
#endif
    if (mode != 2 || size > bytes || size < fixedBytes) { fail(error); return; }
    threadgroup Word sums[8], lookup[scale];
    Word masks[2], before[2] = {0, 0}, symbols = 0;
    #pragma unroll
    for (Word j = 0; j < 8; ++j) {
        const Word m = read32(block + 9 + 4 * j);
        if (j == warp) { masks[0] = m; before[0] = symbols; }
        if (j == warp + 4) { masks[1] = m; before[1] = symbols; }
        symbols += popcount(m);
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
    if (symbols < 2 || totalSize != size || groupAny(!valid, votes, tid, groupSize)) {
        fail(error); return;
    }
    const bool hasA = masks[0] & (1u << lane), hasB = masks[1] & (1u << lane);
    const Word indexA = before[0] + rank(masks[0], lane);
    const Word indexB = before[1] + rank(masks[1], lane);
    const Word a = hasA ? read16(block + fixedBytes + 2 * indexA) : 0u;
    const Word b = hasB ? read16(block + fixedBytes + 2 * indexB) : 0u;
    Word pa, pb;
    const Word sum = scan(tid, a, b, sums, pa, pb);
    if (sum != scale || groupAny((hasA && !a) || (hasB && !b), votes, tid, groupSize)) {
        fail(error); return;
    }
    buildLookup(lookup, t, pa, a);
    buildLookup(lookup, t + 128, pb, b);
    syncGroup();
    if (len) decodeSlice(block + start, stored, len, lookup, out + warp * slice, error);
}
} // namespace gsc_ans
