// Optional whole-byte LZ pass. Include before byte_rans.metal. Input and output
// remain on the device. The ordinary rANS slot wins all size ties.
#define MICA_GSC_LZ 1
namespace gsc_lz {
inline void fail(device Word* error) {
    if ((laneId() & 31u) == 0) setBits(error, 1u);
}

// Compare beyond the known four-byte prefix, including overlapping copies.
// The whole SIMD group stops at the first mismatch or the slice boundary.
inline Word matchLength(device const Byte* src, Word n, Word pos,
                                           Word distance, Word lane) {
    Word length = 4;
    while (length < n - pos) {
        const Word i = pos + length + lane;
        const Word stop = ballot(i >= n || src[i] != src[i - distance]);
        if (stop) return length + firstSet(stop) - 1;
        length += 32;
    }
    return length;
}

// Each stripe has a deterministic dictionary snapshot. Among lanes with the
// same key hash, the nearest preceding lane is tried first. Only the last
// position per hash updates the dictionary. Verify the bytes on every hit.
inline Word parse(device const Byte* src, Word n, threadgroup ushort* dict,
                                      threadgroup Byte* temp, threadgroup Word* flags, thread Plan& plan) {
    const Word lane = laneId();
    if (!n) return 0;
    if (n < 14) return simd_all(lane >= n || src[lane] == src[0]) ? 1u : n;
    for (Word i = lane; i < bins; i += 32) dict[i] = 0;
    for (Word i = lane; i < slice / 32; i += 32) flags[i] = 0;
    syncLanes();
    Word pos = 0;
    while (pos < n) {
        const Word i = pos + lane;
        const bool valid = i + 4 <= n;
        const Word key = valid ? read32(src + i) : 0;
        const Word hash = valid ? ((key * 2654435761u) >> 21) : bins;
        const Word others = peersOf<13>(hash);
        const Word earlier = others & low(lane);
        const Word ref = earlier ? pos + 32 - clz(earlier) : (valid ? Word(dict[hash]) : 0);
        const Word distance = i + 1 - ref;
        const bool match = valid && ref && read32(src + ref - 1) == key;
        syncLanes();
        if (valid && lane == 31 - Word(clz(others))) dict[hash] = (ushort)(i + 1);
        syncLanes();

        Word candidates = ballot(match);
        Word selected = 0, consumed = 0, step = part(n, pos, 32);
        while (candidates) {
            const Word leader = firstSet(candidates) - 1;
            const Word d = simd_shuffle(distance, leader);
            const Word length = matchLength(src, n, pos + leader, d, lane);
            if (!pos && leader == 1 && length + 1 == n) return 1;
            if (lane == leader) selected = length;
            const Word after = leader + length;
            consumed |= low(after) ^ low(leader + 1);
            candidates &= ~low(after);
            if (after > step) step = after;
        }
        const bool live = i < n && !(consumed & (1u << lane));
        const Word active = ballot(live);
        const Word matches = ballot(selected != 0);
        const Word extended = ballot(selected >= 19);
        const Word before = popcount(active & low(lane));
        const Word index = plan.tokens + before;
        const Word body = plan.body + before + popcount(matches & low(lane));
        const Word extra = plan.extra + 2 * popcount(extended & low(lane));
        plan.tokens += popcount(active);
        plan.body += popcount(active) + popcount(matches);
        plan.extra += 2 * popcount(extended);
        if (plan.size() >= n) return n;
        if (selected) {
            setBits(&flags[index >> 5], 1u << (index & 31));
            const Word code = selected >= 19 ? 15u : selected - 4;
            put16(temp + body, distance | (code << 12));
            if (selected >= 19) put16(temp + slice - extra - 2, selected - 19);
        } else if (live) temp[body] = src[i];
        pos += step;
    }
    return plan.size();
}

// Numeric candidate. Adjacent little-endian integers are differenced modulo
// their width. Subtracting a fixed step also represents exact ramps cheaply.
// Each 4 KiB slice has an independent first value, then groups of 32 residuals
// are transposed into low-to-high bit planes using SIMD group votes.
inline Numeric measure(device const Byte* src, Word bytes, Word w) {
    const Word count = bytes / w, lane = laneId();
    const Numeric skip = {0, 0, bytes + 1, 0};
    if (count < 2) return skip;
    const Wide step = (getInt(src + w, w) - getInt(src, w)) & (~0ull >> (64 - w * 8));
    Wide plain = 0, linear = 0;
    for (Word base = 0; base < count; base += 32) {
        const Word i = base + lane;
        if (i < count && (i * w) % slice) {
            const Wide d = getInt(src + i * w, w) - getInt(src + (i - 1) * w, w);
            plain |= zigzag(d, w);
            linear |= zigzag(d - step, w);
        }
        if (simd_any(plain >> (w * 8 - 1)) &&
            simd_any(linear >> (w * 8 - 1))) return skip;
    }
    #pragma unroll
    for (Word d = 16; d; d >>= 1) {
        plain |= as_type<ulong>(simd_shuffle_xor(as_type<uint2>(plain), d));
        linear |= as_type<ulong>(simd_shuffle_xor(as_type<uint2>(linear), d));
    }
    const Word a = 64 - clz(plain), b = 64 - clz(linear);
    const Word bits = b < a ? b : a;
    return {w, bits, numericSize(bytes, w, bits), b < a ? step : 0ull};
}
inline void packNumeric(Word tid, device const Byte* src, Word bytes, device Byte* out, Numeric m) {
    const Word t = tid, warp = t >> 5, lane = t & 31;
    const Word w = m.width, bits = m.bits, count = bytes / w;
    if (!t) {
        out[0] = 5; out[1] = Byte(w); out[2] = Byte(bits);
        putInt(out + 3, m.step, w);
    }
    if (t < bytes % w) out[m.size - bytes % w + t] = src[count * w + t];
    const Word start = warp * (slice / w);
    if (start >= count) return;
    if (!lane) putInt(out + 3 + (warp + 1) * w, getInt(src + start * w, w), w);
    if (!bits) return;
    const Word head = numericHead(bytes, w);
    for (Word base = start; base < count && base < start + slice / w; base += 32) {
        const Word i = base + lane;
        Wide v = 0;
        if (i < count && i != start)
            v = zigzag(getInt(src + i * w, w) - getInt(src + (i - 1) * w, w) - m.step, w);
        for (Word b = 0; b < bits; ++b) {
            const Word plane = ballot(v & 1);
            if (!lane) putInt(out + head + (base / 32 * bits + b) * 4, plane, 4);
            v >>= 1;
        }
    }
}
inline void unpackNumeric(Word tid, device const Byte* src, Word size, Word bytes,
                                             device Byte* out, device Word* error) {
    if (size < 3 || size > bytes) { fail(error); return; }
    const Word w = src[1], bits = src[2];
    if ((w != 1 && w != 2 && w != 4 && w != 8) || bits >= w * 8 ||
        bytes < 2 * w || numericSize(bytes, w, bits) != size) { fail(error); return; }
    const Word t = tid, warp = t >> 5, lane = t & 31;
    const Word count = bytes / w, start = warp * (slice / w);
    if (t < bytes % w) out[count * w + t] = src[size - bytes % w + t];
    if (start >= count) return;
    const Wide step = getInt(src + 3, w);
    Wide carry = getInt(src + 3 + (warp + 1) * w, w);
    const Word head = numericHead(bytes, w);
    for (Word base = start; base < count && base < start + slice / w; base += 32) {
        const Word i = base + lane;
        if (!bits) {
            if (i < count) putInt(out + i * w, carry + step * (i - start), w);
            continue;
        }
        Wide code = 0;
        for (Word b = bits; b; --b) {
            const Word plane = read32(src + head + (base / 32 * bits + b - 1) * 4);
            code = (code << 1) | ((plane >> lane) & 1);
        }
        if (simd_any((i == start || i >= count) && code != 0)) { fail(error); return; }
        Wide delta = i == start ? 0ull : step + ((code >> 1) ^ (0ull - (code & 1)));
        #pragma unroll
        for (Word d = 1; d < 32; d *= 2) {
            const Wide v = as_type<ulong>(simd_shuffle_up(as_type<uint2>(delta), d));
            if (lane >= d) delta += v;
        }
        const Wide value = carry + delta;
        carry = as_type<ulong>(simd_shuffle(as_type<uint2>(value), 31));
        if (i < count) putInt(out + i * w, value, w);
    }
}

// The optional candidate is called only after gsc_encode has finished.
struct gsc_lz_encodeArgs {
    device const Byte* src;
    alignas(8) Word n;
    device Byte* slots;
    device Word* sizes;
};
GSC_KERNEL(gsc_lz_encode) {
    auto [src, n, slots, sizes] = args;
    threadgroup uint votes[8];
    const Word id = gid, t = tid, warp = t >> 5, lane = t & 31;
    if (id >= n / chunk + Word(n % chunk != 0) || groupSize != threads) return;
    const Word bytes = part(n, id * chunk, chunk), old = sizes[id];
    if (bytes < 8 || old <= 2) return;
    device const Byte* block = src + id * chunk;
    device Byte* output = slots + (ulong)id * stride;
    threadgroup Word period, lengths[4];
    threadgroup Numeric numeric[4];
    threadgroup ushort dict[2][bins];
    threadgroup Byte temp[4][slice];
    threadgroup Word flags[4][slice / 32];
    if (!t) period = bytes;
    syncGroup();
    const Word first = read32(block), last = read32(block + bytes - 4);
    for (Word d = 2 + t; d <= bytes / 2 && d + 1 < old; d += threads) {
        if (read32(block + d) == first && read32(block + bytes - d - 4) == last) {
            minWord(&period, d);
            break;
        }
    }
    syncGroup();
    const Word p = period;
    Word best = old;
    if (p < bytes) {
        Word diff = 0;
        for (Word i = p + t; i < bytes; i += threads) diff |= block[i] ^ block[i - p];
        if (!groupAny(diff != 0, votes, tid, groupSize)) best = p + 1;
    }
    const Numeric candidate = measure(block, bytes, 1u << warp);
    if (!lane) numeric[warp] = candidate;
    syncGroup();
    Numeric chosen = {};
    #pragma unroll
    for (Word i = 0; i < 4; ++i) {
        if (numeric[i].size < best) { chosen = numeric[i]; best = chosen.size; }
    }
    const Word len = part(bytes, warp * slice, slice);
    device const Byte* input = block + (len ? warp * slice : 0u);
    Plan plan = {};
    Word stored = len, end = header, start = header;
    if (best > header) {
        // Reuse the two 4 KiB dictionaries to fit the Apple GPU's 32 KiB limit.
        for (Word pair=0; pair<2; ++pair) {
            if (warp/2==pair) stored = parse(input, len, dict[warp&1], temp[warp], flags[warp], plan);
            syncGroup();
        }
        if (lane == 0) lengths[warp] = stored;
        syncGroup();
        #pragma unroll
        for (Word j = 0; j < 4; ++j) {
            if (j < warp) start += lengths[j];
            end += lengths[j];
        }
    }
    if (end >= best) {
        if (chosen.width) {
            if (!t) sizes[id] = best;
            packNumeric(tid, block, bytes, output, chosen);
            return;
        }
        if (best < old) {
            if (!t) { sizes[id] = best; output[0] = 4; }
            for (Word i = t; i < p; i += threads) output[i + 1] = block[i];
        }
        return;
    }
    if (!t) { sizes[id] = end; output[0] = 3; }
    if (!lane) put16(output + 1 + 2 * warp, stored);
    device Byte* out = output + start;
    if (stored == len || stored <= 1) {
        for (Word i = lane; i < stored; i += 32) out[i] = input[i];
        return;
    }
    if (!lane) { put16(out, plan.tokens); put16(out + 2, plan.body); }
    const Word f = plan.flags();
    for (Word i = lane; i < f; i += 32)
        out[4 + i] = Byte(flags[warp][i >> 2] >> ((i & 3) * 8));
    for (Word i = lane; i < plan.body; i += 32) out[4 + f + i] = temp[warp][i];
    for (Word i = lane; i < plan.extra; i += 32)
        out[stored - plan.extra + i] = temp[warp][slice - plan.extra + i];
}

inline Word prefix(Word value, Word lane) {
    #pragma unroll
    for (Word d = 1; d < 32; d <<= 1) {
        const Word left = simd_shuffle_up(value, d);
        if (lane >= d) value += left;
    }
    return value;
}

// Resolve only references wholly below the first pending output. The first
// pending token always qualifies, so a group has at most 32 rounds. Overlapping
// matches read a repeated prefix instead of racing fresh output writes.
inline void expand(device Byte* out, Word pos, Word distance,
                                       Word length, Word pending, Word lane) {
    while (pending) {
        const Word front = simd_shuffle(pos, firstSet(pending) - 1);
        const Word need = length < distance ? length : distance;
        const bool ready = (pending & (1u << lane)) && pos - distance + need <= front;
        if (ready && length <= 32) {
            for (Word j = 0; j < length; ++j)
                out[pos + j] = out[pos - distance + (j < distance ? j : j % distance)];
        }
        Word large = ballot(ready && length > 32);
        while (large) {
            const Word leader = firstSet(large) - 1;
            const Word start = simd_shuffle(pos, leader);
            const Word d = simd_shuffle(distance, leader);
            const Word count = simd_shuffle(length, leader);
            for (Word j = lane; j < count; j += 32)
                out[start + j] = out[start - d + (j < d ? j : j % d)];
            large &= large - 1;
        }
        syncLanes();
        pending &= ~ballot(ready);
    }
}

inline void unpack(device const Byte* data, Word size, Word n, device Byte* out,
                                       device Word* error) {
    const Word lane = laneId();
    if (size == 1 || size == n) {
        for (Word i = lane; i < n; i += 32) out[i] = data[size == 1 ? 0u : i];
        return;
    }
    const Word tokens = read16(data), body = read16(data + 2);
    const Word start = 4 + ((tokens + 31) / 32) * 4;
    if (!tokens || tokens > n || body < tokens || body > 2 * tokens ||
        start + body > size || ((size - start - body) & 1)) { fail(error); return; }
    Word ptr = start, extra = size, written = 0;
    for (Word base = 0; base < tokens; base += 32) {
        const Word mask = read32(data + 4 + (base / 32) * 4);
        const Word count = part(tokens, base, 32);
        const Word consumed = count + popcount(mask);
        if ((mask & ~low(count)) || consumed > start + body - ptr) { fail(error); return; }
        const bool active = lane < count, match = mask & (1u << lane);
        const Word index = ptr + lane + popcount(mask & low(lane));
        const Word token = match ? read16(data + index) : (active ? Word(data[index]) : 0);
        ptr += consumed;
        const Word distance = token & 4095;
        const bool longMatch = match && (token >> 12) == 15;
        const Word extensions = ballot(longMatch);
        const Word used = 2 * popcount(extensions);
        if (used > extra - start - body) { fail(error); return; }
        Word length = match ? (token >> 12) + 4 : Word(active);
        if (longMatch)
            length += read16(data + extra - 2 - 2 * popcount(extensions & low(lane)));
        extra -= used;
        const Word sum = prefix(length, lane);
        const Word pos = written + sum - length;
        written += simd_shuffle(sum, 31);
        if (written > n || simd_any(match && (!distance || distance > pos))) {
            fail(error); return;
        }
        if (active && !match) out[pos] = Byte(token);
        syncLanes();
        expand(out, pos, distance, length, mask, lane);
    }
    if (written != n || ptr != start + body || extra != ptr) fail(error);
}

inline void decode(Word tid, device const Byte* block, Word size, Word bytes,
                                       device Byte* out, device Word* error) {
    const Word t = tid, warp = t >> 5;
    if (block[0] == 5) {
        unpackNumeric(tid, block, size, bytes, out, error);
        return;
    }
    if (block[0] == 4) {
        const Word p = size - 1;
        if (p < 2 || p > bytes / 2) { fail(error); return; }
        for (Word i = t; i < bytes; i += threads) out[i] = block[1 + i % p];
        return;
    }
    if (size < header || size > bytes) { fail(error); return; }
    Word start = header, total = header, stored = 0;
    #pragma unroll
    for (Word j = 0; j < 4; ++j) {
        const Word count = read16(block + 1 + 2 * j);
        if (j == warp) { start = total; stored = count; }
        total += count;
    }
    const Word n = part(bytes, warp * slice, slice);
    if (total != size || !(stored == n || (n && (stored == 1 ||
        (stored >= 9 && stored < n))))) { fail(error); return; }
    if (n) unpack(block + start, stored, n, out + warp * slice, error);
}
} // namespace gsc_lz
