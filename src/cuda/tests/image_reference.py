"""Independent GSC1 image decoder for tests only, using the Python standard library.

Run with the CUDA-enabled shc executable. The CLI encodes synthetic PNGs and
this reader reconstructs their original samples using scalar rANS, cumulative
frequencies and pixel arrays. It does not call the product decoder.
"""
import argparse
from bisect import bisect_right
from itertools import accumulate
from pathlib import Path
import random
from struct import pack, pack_into, unpack_from
import subprocess
import tempfile
from zlib import compress, crc32

SCALE = 4096
CONTEXTS = 190
WIDTH = {3: 256, 4: 512}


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
        quantum = (2, 4, 8, 1) if row < 50 else (2, 2, 4, 4)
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


class Stream:
    """One scalar state per physical row, sharing a forward refill cursor."""

    def __init__(self, data, lanes, lower):
        self.data = data
        self.lower = lower
        self.pos = 1 + 4 * lanes
        require(self.pos <= len(data) and (len(data) - self.pos) % 2 == 0)
        self.states = list(unpack_from(f"<{lanes}I", data, 1))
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
            require(self.pos + 2 <= len(self.data))
            state = state * 65536 + unpack_from("<H", self.data, self.pos)[0]
            self.pos += 2
        self.states[lane] = state
        if not bits:
            return token, token
        leading = 1 if component == 0 else 2 + token % 2
        return token, (leading << bits) + suffix

    def finish(self):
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


def predict(neighbors, errors, pixel, current_errors, component):
    """The reference works with stored tuples, not warp register history."""
    k = component
    chroma = k in (1, 2)
    left, up, corner, _, west, north = [p[k] - (p[0] if chroma else 0) for p in neighbors]
    rough = abs(left - corner) + abs(up - corner) + abs(left - west) + abs(up - north)
    energy = rough + sum(weight * err[k] for weight, err in zip((4, 4, 2, 2), errors))
    level = min(9, (energy + 1).bit_length() - 1)
    base = median(left, up, corner) + (pixel[0] if chroma else 0)
    p = max(0, min(255, base))
    if k == 0:
        a, b, c = neighbors[:3]
        if a == b:
            group = 0 if a == c else 1
        else:
            group = 2 if a == c else 3 if b == c else 4
        return p, group * 10 + level
    cross = current_errors[0] + (2 * current_errors[1] if k == 2 else 0)
    band = (1 if k == 1 else 4) + (cross > 0) + (cross > 6) if chroma else 7
    return p, 30 + level + 10 * (int(p in (0, 255)) + 2 * band)


def predictive_tile(block, w, h, channels, tables):
    size = w * h * channels
    if block[0] == 0:
        require(len(block) == size + 1)
        return block[1:]
    require(block[0] == 1 and len(block) <= size)
    stream = Stream(block, 32, 65536)
    result = bytearray(size)
    pitch = w + 3
    zero = (0, 0, 0, 0)
    pixels = [zero] * (pitch * (h + 2))
    errors = [zero] * len(pixels)
    # Iterate the diagonal, component and physical row in refill order.
    offsets = (1, pitch, pitch + 1, pitch - 1, 2, 2 * pitch)
    for diagonal in range(w + 2 * h - 2):
        points = []
        for y in range(h):
            x = diagonal - y * 2
            if 0 <= x < w:
                at = (y + 2) * pitch + x + 2
                ns = [pixels[at - d] for d in offsets]
                es = [errors[at - d] for d in offsets[:4]]
                points.append((at, x, y, ns, es, [0] * 4, [0] * 4))
        labels = [0] * h
        for k in range(channels):
            for _, _, y, ns, es, pixel, err in points:
                p, ctx = predict(ns, es, pixel, err, k)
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
                    v = unfold(symbol, p, 256)
                pixel[k] = v
                err[k] = abs(v - p)
        for at, x, y, _, _, pixel, err in points:
            pixels[at], errors[at] = tuple(pixel), tuple(err)
            g, r, b, a = pixel
            i = (y * w + x) * channels
            result[i:i + channels] = bytes((r, g, b, a)[:channels])
    stream.finish()
    return bytes(result)


def decode_image(data):
    """Return width, height, channel count and interleaved RGB(A) bytes."""
    require(52 <= len(data) <= 512 << 20)
    require(crc32(data[:-4]) == unpack_from("<I", data, len(data) - 4)[0])
    tag, mode, size, w, h, stride, c, blocks, aux, length, checksum = unpack_from("<4s10I", data)
    require(tag == b"GSC1" and mode in WIDTH)
    require(1 <= w <= 32768 and 1 <= h <= 32768 and w * h <= 1 << 28)
    require(c in (3, 4) and stride == w * c and size == h * stride)
    width = WIDTH[mode]
    require(blocks == ((w + width - 1) // width) * ((h + 31) // 32))
    start = 44 + aux + (blocks + 1) * 4
    require(start + length + 4 == len(data))
    offsets = unpack_from(f"<{blocks + 1}I", data, 44 + aux)
    require(offsets[0] == 0 and offsets[-1] == length)
    require(all(2 <= b - a for a, b in zip(offsets, offsets[1:])))
    model = data[44:44 + aux]
    if mode == 3:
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
            if mode == 3:
                samples = predictive_tile(region, tw, th, c, tables)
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


def fixtures():
    rng = random.Random(52172)
    for c in (3, 4):
        # Odd extents force full tiles and both partial edges. Deliberately
        # leave nonzero colors underneath alpha zero.
        w, h = 257, 35
        data = bytearray()
        for y in range(h):
            for x in range(w):
                v = (3 * x + 5 * y) % 256
                data.extend((v, (x * x + y) % 256, (v + x) % 256, 0 if x % 3 else v)[:c])
        yield 3, w, h, c, bytes(data)
        yield 3, w, h, c, rng.randbytes(w * h * c)
        w, h = 513, 33
        for count in (2, 17, 256):
            table = [bytes((i, 255 - i, i ^ 127, (i & 1) * 255)[:c]) for i in range(count)]
            data = b"".join(table[(x * 3 + y * 5) % count] for y in range(h) for x in range(w))
            yield 4, w, h, c, data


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
    if mode == 3:
        yield replace(44, b"\xff")
    else:
        yield replace(48, data[44:48])
        yield replace(44 + aux // 2, bytes(aux // 2))
    if data[first] == (1 if mode == 3 else 2):
        yield replace(first + 1, bytes(4))


def run_cli(executable):
    checked = damaged = 0
    tested = set()
    with tempfile.TemporaryDirectory(prefix="mica-images-") as scratch:
        root = Path(scratch)
        for i, (mode, w, h, c, pixels) in enumerate(fixtures()):
            src, dst = root / f"源图-{i}.png", root / f"encoded-{i}.gsc"
            src.write_bytes(png(w, h, c, pixels))
            subprocess.run([executable, "pack", "gsc1", src, dst], check=True, stdout=subprocess.PIPE)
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
                if result.returncode == 0:
                    raise AssertionError("CUDA accepted a damaged frame")
                damaged += 1
    print(f"GSC1 images: {checked} independent decodes, {damaged} damaged frames rejected")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shc", type=Path, help="path to the CUDA-enabled shc executable")
    run_cli(parser.parse_args().shc.resolve())
