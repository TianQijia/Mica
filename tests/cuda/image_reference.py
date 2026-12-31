"""Independent GSC1 image decoder for tests only, using the Python standard library.

Run with the GPU-enabled shc executable. The CLI encodes synthetic PNGs and
this reader reconstructs their original samples using scalar rANS, cumulative
frequencies and pixel arrays. It does not call the product decoder.
"""
import argparse
from bisect import bisect_right
from itertools import accumulate
from pathlib import Path
import random
from struct import iter_unpack, pack, unpack_from
import subprocess
import tempfile
from zlib import compress, crc32, decompress

SCALE = 4096
CONTEXTS = 250
GREEN_CONTEXTS = 110
WIDTH = {3: 128, 4: 512, 5: 512}
COEFFICIENT_BYTES = 3 * 32 * 12 * 2


def require(valid):
    if not valid:
        raise ValueError("Malformed GSC1 image frame")


def unfold(symbol, prediction, values):
    """Enumerate near neighbors first, dropping nonexistent edge values."""
    edge = min(prediction, values - 1 - prediction)
    if symbol > 2 * edge:
        return symbol if prediction == edge else values - 1 - symbol
    return prediction + ((symbol >> 1) ^ -(symbol & 1))


def median(left, up, corner):
    return sorted((left, up, left + up - corner))[1]


def predictor_tables(data):
    require(CONTEXTS <= len(data) <= 36 * CONTEXTS and len(data) % 4 == 0)
    pos = CONTEXTS
    tables = []
    for row, tag in enumerate(data[:CONTEXTS]):
        f = [0] * 18
        if tag < 18:
            f[tag] = SCALE
        else:
            end = pos + tag - 17
            require(tag <= 51 and end <= len(data))
            column = 0
            while pos < end:
                column += 1
                require(column < 18)
                value = data[pos]
                pos += 1
                if value >= 128:
                    require(pos < end and 1 <= data[pos] <= 31)
                    value = value - 128 + 128 * data[pos]
                    pos += 1
                f[column] = value
            f[0] = SCALE - sum(f)
            require(f[0] >= 0 and f[column] and sum(x != 0 for x in f) >= 2)
        quantum = (2, 4, 8, 1) if row < GREEN_CONTEXTS else (2, 2, 4, 4)
        require(all(x % q == 0 for x, q in zip(f[14:], quantum)))
        tables.append(list(accumulate(f)))
    require(len(data) - pos < 4 and not any(data[pos:]))
    return tables


def palette_tables(data, channels):
    require(16 <= len(data) <= 2048 and len(data) % 8 == 0)
    count = len(data) // 8
    colors = [data[i:i + 4] for i in range(0, count * 4, 4)]
    keys = [(g, r, b, a) for r, g, b, a in colors]
    require(all(x < y for x, y in zip(keys, keys[1:])))
    require(channels == 4 or all(c[3] == 255 for c in colors))
    words = unpack_from(f"<{count}I", data, count * 4)
    tables = []
    for ctx in range(8):
        codes = [(word >> (ctx * 4)) & 15 for word in words]
        if not any(codes):
            require(ctx != 0)
            tables.append(None)
            continue
        require(max(codes) == 15)
        weights = [1 << (code - 1) if code else 0 for code in codes]
        floor = sum(weights) // SCALE
        weights = [max(0, weight - floor) for weight in weights]
        total = sum(weights)
        active = [int(x != 0) for x in codes]
        free = SCALE - sum(active)
        tables.append([n + free * mass // total
                       for n, mass in zip(accumulate(active), accumulate(weights))])
    return [color[:channels] for color in colors], tables


def packed_states(data, rows):
    """Read the region-local state header. Only active rows are stored."""
    require(len(data) >= 2 and data[1] <= 2)
    kind = data[1]
    if not kind:
        require(len(data) >= 2 + 4 * rows)
        return list(unpack_from(f"<{rows}I", data, 2)), 2 + 4 * rows
    pos = 2
    mask = (1 << rows) - 1
    if kind == 2:
        require(len(data) >= 6)
        mask = unpack_from("<I", data, pos)[0]
        require(mask < 1 << rows)
        pos += 4
    count = mask.bit_count()
    size = (count + 1) // 2
    require(pos + size <= len(data))
    exponents = int.from_bytes(data[pos:pos + size], "little")
    require(exponents < 1 << (4 * count))
    pos += size
    widths = [16 + ((exponents >> (4 * i)) & 15) for i in range(count)]
    bits = sum(widths)
    size = (bits + 7) // 8
    require(pos + size <= len(data))
    value = int.from_bytes(data[pos:pos + size], "little")
    require(value < 1 << bits)
    states = []
    index, previous = 0, 65536
    for row in range(rows):
        if (mask >> row) & 1:
            k = widths[index]
            state = (1 << k) + (value % (1 << k))
            require(kind != 2 or state != previous)
            previous = state
            value >>= k
            index += 1
        states.append(previous)
    return states, pos + size


class Stream:
    """One scalar state per physical row, sharing a forward refill cursor."""

    def __init__(self, data, lanes, lower, borrow=False):
        self.data = data
        self.lower = lower
        self.pending = None
        self.no_refill = False
        self.borrow = borrow
        if borrow:
            self.states, self.pos = packed_states(data, lanes)
        else:
            self.pos = 1 + 4 * lanes
            require(self.pos <= len(data))
            self.states = list(unpack_from(f"<{lanes}I", data, 1))
        require((len(data) - self.pos) % 2 == 0)
        require(all(lower <= x < lower * 65536 for x in self.states))

    def read(self, lane, table, component=None):
        require(table is not None)
        quotient, slot = divmod(self.states[lane], SCALE)
        token = bisect_right(table, slot)
        start = 0 if token == 0 else table[token - 1]
        state = quotient * (table[token] - start) + slot - start
        bits = 0
        if component == 0 and 12 <= token <= 16:
            bits = token - 9
        elif component and token >= 8:
            bits = (token - 8) // 2 + 2
        state, suffix = divmod(state, 1 << bits)
        if state < self.lower:
            require(not self.no_refill)
            if self.pending is None:
                require(self.pos + 2 <= len(self.data))
                word = unpack_from("<H", self.data, self.pos)[0]
                self.pos += 2
            else:
                word, self.pending = self.pending, None
            state = state * 65536 + word
        self.states[lane] = state
        if not bits:
            return token, token
        leading = 1 if component == 0 else 2 + token % 2
        return token, (leading << bits) + suffix

    def complete_row(self, lane):
        require(self.pending is None)
        delta = self.states[lane] - self.lower
        require(0 <= delta <= 65536)
        self.states[lane] = self.lower
        self.no_refill = delta == 0
        if delta:
            self.pending = delta - 1

    def finish(self):
        require(self.pending is None)
        require(self.pos == len(self.data) and all(x == self.lower for x in self.states))


def indexed_tile(block, w, h, colors, tables):
    size = w * h
    if block[0] == 0:
        require(len(block) == size + 1)
        indices = block[1:]
    elif block[0] == 1:
        require(len(block) == 2)
        indices = block[1:] * size
    else:
        require(block[0] == 2 and len(block) <= size)
        indices = bytearray(size)
        stream = Stream(block, h, 32768)
        for diagonal in range(w + h - 1):
            for y in range(max(0, diagonal + 1 - w), min(h, diagonal + 1)):
                x = diagonal - y
                at = y * w + x
                left = indices[at - 1] if x else 0
                up = indices[at - w] if y else 0
                corner = indices[at - w - 1] if y and x else 0
                activity = abs(left - corner) + abs(up - corner)
                ctx = min(7, (activity + 1).bit_length() - 1)
                symbol, _ = stream.read(y, tables[ctx])
                indices[at] = unfold(symbol, median(left, up, corner), len(colors))
        stream.finish()
    require(max(indices) < len(colors))
    return b"".join(colors[i] for i in indices)


def fit_correction(coeff, component, pixel, neighbors, values, med, baseline, rough):
    """Signed fixed-point correction using only samples from prior diagonals."""
    k = component
    left, up, corner, right, west, north, ttl, ttr, tll, lll, ttt, ttll = values
    ax = abs(left - corner) + abs(up - north)
    ay = abs(up - corner) + abs(left - west)
    if ax > 2 * ay:
        edge = 0
    elif ay > 2 * ax:
        edge = 1
    else:
        edge = 2 if (left - corner) * (up - corner) > 0 else 3
    features = [left - med, up - med, corner - med, right - med]
    near_edge = baseline < 6 or baseline > 249
    if k == 0:
        band = (rough > 4) + (rough > 24) + (rough > 80) + 4 * near_edge
        features.extend((left - west, up - north, up - ttl, up - ttr, corner - tll,
                         left - lll, up - ttt, corner - ttll))
    else:
        g = pixel[0]
        red_delta = pixel[1] - g
        gl, gu, gd, gr = [p[0] for p in neighbors[:4]]
        green_error = g - median(gl, gu, gd)
        band = (rough > 15) + 2 * near_edge + 4 * (abs(green_error) > 4)
        weights = []
        for i, sample in enumerate(neighbors[:4]):
            dist = abs(g - sample[0])
            if k == 2:
                dist += abs(red_delta - (sample[1] - sample[0]))
            q = 1 + 8192 // (dist * dist + 8)
            weights.append(q if i < 2 else q // 2)
        numerator = 8 * sum(w * v for w, v in zip(weights, features))
        # The device's signed quotient truncates toward zero, unlike Python //.
        mean = abs(numerator) // sum(weights)
        if numerator < 0:
            mean = -mean
        features.extend((green_error, max(0, min(255, baseline)) - baseline,
                         median(gl + left, gu + up, gd + corner) - baseline,
                         mean, g - gl, g - gu))
        if k == 2:
            features.extend((red_delta - neighbors[0][1] + gl,
                             red_delta - neighbors[1][1] + gu))
        else:
            features.extend((g - gd, g - gr))
    weights = coeff[k * 32 + edge + 4 * band]
    return sum(a * b for a, b in zip(features, weights))


def predict(neighbors, errors, pixel, current_errors, component, coeff, interior):
    """Use individually reconstructed samples to select the predictor model."""
    k = component
    chroma = k in (1, 2)
    values = [p[k] - (p[0] if chroma else 0) for p in neighbors]
    left, up, corner, _, west, north = values[:6]
    rough = abs(left - corner) + abs(up - corner) + abs(left - west) + abs(up - north)
    med = median(left, up, corner)
    baseline = med + (pixel[0] if chroma else 0)
    correction = 0
    if coeff is not None and interior and k < 3:
        correction = fit_correction(coeff, k, pixel, neighbors, values, med, baseline, rough)
    p = max(0, min(255, baseline + ((correction + 512) >> 10)))
    guide = -current_errors[0] if k == 1 else current_errors[1] if k == 2 else 0
    reverse = coeff is not None and (correction + 512) % 1024 + 32 * guide < 512
    energy = rough + sum(weight * err[k] for weight, err in zip((4, 4, 2, 2), errors))
    if coeff is not None:
        energy += 4 * abs(p - baseline)
    level = min(9, (energy + 1).bit_length() - 1)
    if k == 0:
        a, b, c, right, west = neighbors[:5]
        upper_run = b == right
        left_run = a == west
        if a == b:
            group = int(a != c) + 2 * upper_run
        elif a == c:
            group = 4 + upper_run
        elif b == c:
            group = 6 + left_run
        else:
            group = 9 if upper_run else 10 if left_run else 8
        return p, group * 10 + level, reverse
    cross = abs(current_errors[0]) + (2 * abs(current_errors[1]) if k == 2 else 0)
    band = (1 if k == 1 else 4) + (cross > 0) + (cross > 6) if chroma else 7
    return p, 90 + level + 10 * (int(p in (0, 255)) + 2 * band), reverse


def predictive_tile(block, w, h, channels, tables, coeff):
    size = w * h * channels
    if block[0] == 0:
        require(len(block) == size + 1)
        return block[1:]
    require(block[0] in (1, 2) and len(block) <= size)
    borrow = block[0] == 2
    stream = Stream(block, h if borrow else 32, 65536, borrow)
    result = bytearray(size)
    pitch = w + 4
    zero = (0, 0, 0, 0)
    pixels = [zero] * (pitch * (h + 3))
    errors = [zero] * len(pixels)
    # Iterate the diagonal, component and physical row in refill order.
    offsets = (1, pitch, pitch + 1, pitch - 1, 2, 2 * pitch)
    if coeff is not None:
        offsets += (2 * pitch + 1, 2 * pitch - 1, pitch + 2, 3, 3 * pitch, 2 * pitch + 2)
    for diagonal in range(w + 2 * h - 2):
        points = []
        for y in range(h):
            x = diagonal - y * 2
            if 0 <= x < w:
                at = (y + 3) * pitch + x + 3
                ns = [pixels[at - d] for d in offsets]
                es = [errors[at - d] for d in offsets[:4]]
                points.append((at, x, y, ns, es, [0] * 4, [0] * 4))
        labels = [0] * h
        for k in range(channels):
            for _, x, y, ns, es, pixel, err in points:
                p, ctx, reverse = predict(ns, es, pixel, err, k, coeff, x and y)
                if k == 0:
                    label, symbol = stream.read(y, tables[ctx], k)
                    labels[y] = label
                    if 4 <= label < 12:
                        symbol -= 4
                label = labels[y]
                if label < 4:
                    v = ns[label][k]
                elif label == 17:
                    v = p
                else:
                    if k:
                        _, symbol = stream.read(y, tables[ctx], k)
                    v = 255 - unfold(symbol, 255 - p, 256) if reverse else unfold(symbol, p, 256)
                pixel[k] = v
                err[k] = v - p
        if borrow and diagonal >= w - 1 and (diagonal + 1 - w) % 2 == 0:
            stream.complete_row((diagonal + 1 - w) // 2)
        for at, x, y, _, _, pixel, err in points:
            pixels[at], errors[at] = tuple(pixel), tuple(map(abs, err))
            g, r, b, a = pixel
            i = (y * w + x) * channels
            result[i:i + channels] = bytes((r, g, b, a)[:channels])
    stream.finish()
    return bytes(result)


def decode_image(data):
    """Return width, height, channel count and interleaved RGB(A) bytes."""
    require(52 <= len(data) <= 512 << 20)
    tag, mode, size, w, h, stride, c, blocks, aux, length, checksum = unpack_from("<4s10I", data)
    require(tag == b"GSC1" and mode in WIDTH)
    require(1 <= w <= 32768 and 1 <= h <= 32768 and w * h <= 1 << 28)
    require(c in (3, 4) and stride == w * c and size == h * stride)
    width = WIDTH[mode]
    require(blocks == ((w + width - 1) // width) * ((h + 31) // 32))
    start = 44 + aux + (blocks + 1) * 4
    raster_end = start + length + 4
    require(raster_end <= len(data))
    if raster_end != len(data):
        tail = data[raster_end:]
        require(len(tail) >= 16)
        magic, pre, post = unpack_from("<4sII", tail)
        require(magic == b"GSM1" and pre + post > 0 and pre + post + 16 == len(tail))
        require(crc32(data[raster_end-4:-4]) == unpack_from("<I", tail, len(tail)-4)[0])
        for region in (tail[12:12+pre], tail[12+pre:-4]):
            pos = 0
            while pos < len(region):
                require(len(region)-pos >= 12)
                length_i = unpack_from(">I", region, pos)[0]
                end = pos + 8 + length_i
                require(end + 4 <= len(region))
                require(crc32(region[pos+4:end]) == unpack_from(">I", region, end)[0])
                pos = end+4
        data = data[:raster_end]
    require(crc32(data[:-4]) == unpack_from("<I", data, len(data)-4)[0])
    offsets = unpack_from(f"<{blocks + 1}I", data, 44 + aux)
    require(offsets[0] == 0 and offsets[-1] == length)
    require(all(2 <= b - a for a, b in zip(offsets, offsets[1:])))
    model = data[44:44 + aux]
    coeff = None
    if mode == 5:
        require(len(model) >= COEFFICIENT_BYTES + CONTEXTS)
        coeff = tuple(iter_unpack("<12h", model[:COEFFICIENT_BYTES]))
        require(all(-3072 <= v <= 3072 for row in coeff for v in row))
        model = model[COEFFICIENT_BYTES:]
    if mode in (3, 5):
        tables = predictor_tables(model)
    else:
        colors, tables = palette_tables(model, c)
        require(len(colors) <= w * h)
    out = bytearray(size)
    block_id = 0
    for y in range(0, h, 32):
        th = min(32, h - y)
        for x in range(0, w, width):
            tw = min(width, w - x)
            region = data[start + offsets[block_id]:start + offsets[block_id + 1]]
            block_id += 1
            if mode in (3, 5):
                samples = predictive_tile(region, tw, th, c, tables, coeff)
            else:
                samples = indexed_tile(region, tw, th, colors, tables)
            for j in range(th):
                at = (y + j) * stride + x * c
                out[at:at + tw * c] = samples[j * tw * c:(j + 1) * tw * c]
    require(crc32(out) == checksum)
    return w, h, c, bytes(out)


def png_chunk(name, payload):
    return pack(">I", len(payload)) + name + payload + pack(">I", crc32(name + payload))


def png(w, h, channels, pixels):
    header = pack(">IIBBBBB", w, h, 8, 2 if channels == 3 else 6, 0, 0, 0)
    rows = b"".join(b"\0" + pixels[y * w * channels:(y + 1) * w * channels] for y in range(h))
    return (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", header)
            + png_chunk(b"IDAT", compress(rows)) + png_chunk(b"IEND", b""))


def single_tile(mode, width, height, channels, pixels, model, block):
    size = len(pixels)
    header = pack("<4s10I", b"GSC1", mode, size, width, height, width * channels, channels, 1,
                  len(model), len(block), crc32(pixels))
    frame = header + model + pack("<II", 0, len(block)) + block
    return frame + pack("<I", crc32(frame))


def independent_frames():
    """Construct short, legal streams without calling the GPU encoder."""
    w = 113
    # Every green token is 12, followed by a 3-bit suffix. Each additional
    # component has residual zero. Unused lanes stay at their initial state.
    suffixes = [(i * 3) % 8 for i in range(w)]
    p = 0
    rgb = bytearray()
    for suffix in suffixes:
        p = unfold(8 + suffix, p, 256)
        rgb.extend((p, p, p))
    state, words = 65536, []
    for suffix in reversed(suffixes):
        if state >= 1 << 29:
            words.append(pack("<H", state % 65536))
            state //= 65536
        state = state * 8 + suffix
    model = bytes([12]) * GREEN_CONTEXTS + bytes(CONTEXTS - GREEN_CONTEXTS + 2)
    block = b"\1" + pack("<I", state) + pack("<I", 65536) * 31 + b"".join(reversed(words))
    yield single_tile(3, w, 1, 3, rgb, model, block), w, 1, 3, bytes(rgb)

    # Two equally weighted colors in every context. On the first row the
    # predictor is the previous index, so the residual is a change bit.
    palette = (bytes((9, 0, 87, 0)), bytes((0, 81, 64, 255)))
    indices = [(i // 3 + i // 7) % 2 for i in range(w)]
    rgba = b"".join(palette[i] for i in indices)
    state, words = 32768, []
    for i in reversed(range(w)):
        change = indices[i] ^ (indices[i - 1] if i else 0)
        if state >= 1 << 30:
            words.append(pack("<H", state % 65536))
            state //= 65536
        q, r = divmod(state, 2048)
        state = 4096 * q + 2048 * change + r
    model = b"".join(palette) + b"\xff" * 8
    block = b"\2" + pack("<I", state) + b"".join(reversed(words))
    yield single_tile(4, w, 1, 4, rgba, model, block), w, 1, 4, rgba

    # Give each green model a single -1.0 coefficient for left - west.
    # All green residuals are +1, except at the lower bound where the
    # one-sided rank 2 represents +2. Red and blue track green exactly.
    h = 4
    coeff = [0] * (COEFFICIENT_BYTES // 2)
    for group in range(32):
        coeff[group * 12 + 4] = -1024
    model = pack("<1152h", *coeff) + bytes([6]) * GREEN_CONTEXTS + bytes(CONTEXTS - GREEN_CONTEXTS + 2)
    block = b"\1" + pack("<I", 65536) * 32
    rows = []
    for y in range(h):
        row = []
        for x in range(w):
            left = row[-1] if x else 0
            up = rows[-1][x] if y else 0
            corner = rows[-1][x - 1] if x and y else 0
            p = median(left, up, corner)
            if x and y:
                p += (row[-2] if x >= 2 else 0) - left
            row.append(unfold(2, max(0, min(255, p)), 256))
        rows.append(row)
    rgb = b"".join(bytes([x]) * 3 for row in rows for x in row)
    yield single_tile(5, w, h, 3, rgb, model, block), w, h, 3, rgb


def read_png(data, w, h, c):
    require(data[:8] == b"\x89PNG\r\n\x1a\n")
    require(unpack_from(">II5B", data, 16) == (w, h, 8, 2 if c == 3 else 6, 0, 0, 0))
    p = 8
    body = bytearray()
    while p < len(data):
        n, tag = unpack_from(">I4s", data, p)
        end = p + 8 + n
        require(end + 4 <= len(data) and crc32(data[p + 4:end]) == unpack_from(">I", data, end)[0])
        if tag == b"IDAT":
            body.extend(data[p + 8:end])
        p = end + 4
    filtered = decompress(body)
    stride = 1 + w * c
    require(len(filtered) == h * stride)
    # Independent inverse for all five PNG filters, including the legacy
    # filter-zero stored exporter. Verify exact straight RGB(A) bytes.
    out = bytearray(w * h * c)
    for y in range(h):
        f = filtered[y * stride]
        require(f <= 4)
        base = y * (stride - 1)
        for x in range(stride - 1):
            a = out[base + x - c] if x >= c else 0
            b = out[base + x - (stride - 1)] if y else 0
            d = out[base + x - (stride - 1) - c] if y and x >= c else 0
            if f == 0:
                pred = 0
            elif f == 1:
                pred = a
            elif f == 2:
                pred = b
            elif f == 3:
                pred = (a + b) // 2
            else:
                p = a + b - d
                da, db, dd = abs(p - a), abs(p - b), abs(p - d)
                pred = a if da <= db and da <= dd else b if db <= dd else d
            out[base+x] = (filtered[y * stride + 1 + x] + pred) & 255
    return bytes(out)


def fixtures():
    rng = random.Random(52172)
    for c in (3, 4):
        # Odd extents force full tiles and both partial edges. Deliberately
        # leave nonzero colors underneath alpha zero.
        w, h = 513, 65
        data = bytearray()
        for y in range(h):
            for x in range(w):
                v = (3 * x + 5 * y) % 256
                data.extend((v, (x * x + y) % 256, (v + x) % 256, 0 if x % 3 else v)[:c])
        yield 3, w, h, c, bytes(data)
        yield 5, w, h, c, bytes(data)
        # Alternate full-color copies and predictable linear ramps, spanning
        # both the 128/512-column and 32-row restart boundaries.
        rows = []
        for y in range(h):
            row = []
            for x in range(w):
                if y and 1 <= x < w - 1 and x % 8 < 4:
                    choice = (row[-1], rows[-1][x], rows[-1][x - 1], rows[-1][x + 1])
                    row.append(choice[x % 8])
                else:
                    v = (x - y) % 256
                    row.append(bytes(((v + x // 8) % 256, v, v, y % 3 * 127)[:c]))
            rows.append(row)
        yield 3, w, h, c, b"".join(sample for row in rows for sample in row)
        yield 5, w, h, c, b"".join(sample for row in rows for sample in row)
        yield 3, w, h, c, rng.randbytes(w * h * c)
        w, h = 513, 33
        for count in (2, 17, 256):
            table = [bytes((i, 255 - i, i ^ 127, (i & 1) * 255)[:c]) for i in range(count)]
            data = b"".join(table[(x * 3 + y * 5) % count] for y in range(h) for x in range(w))
            yield 4, w, h, c, data
        black = bytes(c)
        red = bytes((255, 0, 0, 0)[:c])
        yield 4, w, h, c, (black * (w - 1) + red) * h


def mutations(data):
    """Recompute the outer CRC so damaged contents exercise inner checks."""
    mode = unpack_from("<I", data, 4)[0]
    blocks, aux = unpack_from("<II", data, 28)
    pos = 44 + aux
    first = pos + 4 * (blocks + 1)

    def replace(offset, part):
        packet = bytearray(data[:-4])
        packet[offset:offset + len(part)] = part
        return bytes(packet) + pack("<I", crc32(packet))

    yield replace(40, bytes([data[40] ^ 1]))
    yield replace(pos + 4, bytes(4))
    yield replace(first, b"\xff")
    if mode == 5:
        yield replace(44, pack("<h", 3073))
    if mode in (3, 5):
        start = 44 + (COEFFICIENT_BYTES if mode == 5 else 0)
        yield replace(start, b"\xff")
        # The first table sums correctly but gives green token 14 a range
        # of 1, which cannot use a single 16-bit renormalization word.
        # The second consists of singleton rows with nonzero pad bytes.
        for model in (bytes([31]) + bytes(CONTEXTS - 1 + 13) + b"\1",
                      bytes(CONTEXTS) + b"\1\0"):
            packet = (data[:32] + pack("<I", start - 44 + len(model))
                      + data[36:start] + model + data[pos:-4])
            yield packet + pack("<I", crc32(packet))
    else:
        yield replace(48, data[44:48])
        yield replace(44 + aux // 2, bytes(aux // 2))
    if data[first] == (2 if mode == 4 else 1):
        yield replace(first + 1, bytes(4))


def run_cli(executable):
    authored = checked = damaged = 0
    tested = set()
    with tempfile.TemporaryDirectory(prefix="mica-images-") as scratch:
        root = Path(scratch)
        for i, (packet, w, h, c, pixels) in enumerate(independent_frames()):
            src, dst = root / f"cpu-{i}.gsc", root / f"decoded-{i}.png"
            require(decode_image(packet) == (w, h, c, pixels))
            src.write_bytes(packet)
            subprocess.run([executable, "unpack", src, dst], check=True, stdout=subprocess.PIPE)
            if read_png(dst.read_bytes(), w, h, c) != pixels:
                raise AssertionError(f"changed samples in CPU-authored image {i}")
            authored += 1
        for i, (mode, w, h, c, pixels) in enumerate(fixtures()):
            src, dst = root / f"源图-{i}.png", root / f"encoded-{i}.gsc"
            src.write_bytes(png(w, h, c, pixels))
            flags = ["--fast"] if mode == 3 else []
            subprocess.run([executable, "pack", "gsc1", "--pixels", *flags, src, dst], check=True, stdout=subprocess.PIPE)
            packet = dst.read_bytes()
            require(unpack_from("<I", packet, 4)[0] == mode)
            if decode_image(packet) != (w, h, c, pixels):
                raise AssertionError(f"changed pixels in image fixture {i}")
            checked += 1
            if mode in tested:
                continue
            tested.add(mode)
            for bad in mutations(packet):
                try:
                    decode_image(bad)
                except ValueError:
                    pass
                else:
                    raise AssertionError("reference accepted a damaged frame")
                path = root / "invalid.gsc"
                path.write_bytes(bad)
                result = subprocess.run([executable, "verify", path], capture_output=True)
                if result.returncode != 1:
                    raise AssertionError(f"expected CLI rejection, got status {result.returncode}")
                damaged += 1
    print(f"GSC1 images: {authored} CPU-authored frames, {checked} independent decodes, {damaged} rejections")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shc", type=Path, help="path to the GPU-enabled shc executable")
    args = parser.parse_args()
    run_cli(args.shc.resolve())
