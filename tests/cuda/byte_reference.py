"""Independent GSC1 byte-frame reference for conformance tests only.

This module has no CUDA dependencies. It deliberately uses integer division,
serial symbol order and byte slices instead of the GPU's warp operations.
"""
import argparse
from collections import Counter
from hashlib import sha256
import random
from struct import pack, unpack_from
import subprocess
from zlib import crc32

BLOCK = 16384
SLICE = 4096
STRIDE = BLOCK + 4
SCALE = 2048
LOWER = 32768
HEADER = 41


def require(ok):
    if not ok:
        raise ValueError("malformed GSC entropy block")


def frequencies(data):
    """Return cumulative frequency, count pairs in byte order."""
    counts = Counter(data)
    n = len(data)
    remaining = SCALE - len(counts)
    weight = {s: max(0, counts[s] - n // SCALE) for s in sorted(counts)}
    total = sum(weight.values())
    acc = cdf = 0
    model = {}
    for rank, (symbol, w) in enumerate(weight.items(), 1):
        acc += w
        end = rank + acc * remaining // total
        model[symbol] = cdf, end - cdf
        cdf = end
    return model


def encode_slice(data, model):
    if not data:
        return b""
    if data.count(data[0]) == len(data):
        return data[:1]
    states = [LOWER] * 32
    words = []
    for base in reversed(range(0, len(data), 32)):
        group = bytearray()
        for lane, symbol in enumerate(data[base:base + 32]):
            cdf, freq = model[symbol]
            x = states[lane]
            if x >= (1 << 31) // SCALE * freq:
                group.extend(pack("<H", x & 65535))
                x //= 65536
            q, r = divmod(x, freq)
            states[lane] = SCALE * q + r + cdf
        words.append(group)
    wire = pack("<32I", *states) + b"".join(reversed(words))
    return wire if len(wire) < len(data) else data


def encode_block(data):
    require(1 <= len(data) <= BLOCK)
    model = frequencies(data)
    if len(model) == 1:
        return b"\1" + data[:1]
    parts = [encode_slice(data[i:i + SLICE], model) for i in range(0, BLOCK, SLICE)]
    header = pack("<B4H", 2, *map(len, parts))
    mask = sum(1 << s for s in model).to_bytes(32, "little")
    freq = b"".join(pack("<H", f) for _, f in model.values())
    wire = header + mask + freq + b"".join(parts)
    return wire if len(wire) <= len(data) else b"\0" + data


def decode_slice(data, n, lookup):
    if len(data) == n:
        return data
    if len(data) == 1 and n:
        return data * n
    require(128 <= len(data) < n and len(data) % 2 == 0)
    states = list(unpack_from("<32I", data))
    require(all(LOWER <= x < 1 << 31 for x in states))
    p = 128
    output = bytearray()
    for i in range(n):
        lane = i % 32
        q, slot = divmod(states[lane], SCALE)
        symbol, base, freq = lookup[slot]
        output.append(symbol)
        x = q * freq + slot - base
        if x < LOWER:
            require(p + 2 <= len(data))
            x = x * 65536 + unpack_from("<H", data, p)[0]
            p += 2
        states[lane] = x
    require(p == len(data) and all(x == LOWER for x in states))
    return bytes(output)


def u16(data, p):
    return unpack_from("<H", data, p)[0]


def lz_slice(data):
    """Serial dictionary snapshots, including positions skipped by the parse."""
    n = len(data)
    if not n or data.count(data[0]) == n:
        return data[:1]
    if n < 14:
        return data
    dictionary, flags = {}, []
    body, extensions = bytearray(), []
    pos = tokens = 0
    while pos < n:
        stop = min(pos + 32, n)
        previous = {}
        for i in range(pos, min(stop, n - 3)):
            key = unpack_from("<I", data, i)[0]
            bucket = (key * 2654435761 & 0xffffffff) >> 21
            old = dictionary.get(bucket)
            dictionary[bucket] = i
            if old is not None and data[old:old + 4] == data[i:i + 4]:
                previous[i] = old
        while pos < stop:
            if tokens % 32 == 0:
                flags.append(0)
            if pos in previous:
                old = previous[pos]
                length = 4
                while pos + length < n and data[old + length] == data[pos + length]:
                    length += 1
                flags[-1] |= 1 << (tokens % 32)
                body += pack("<H", (pos - old) | (min(15, length - 4) << 12))
                if length >= 19:
                    extensions.append(length - 19)
                pos += length
            else:
                body.append(data[pos])
                pos += 1
            tokens += 1
        if 4 + len(flags) * 4 + len(body) + len(extensions) * 2 >= n:
            return data
    return (pack("<HH", tokens, len(body)) + pack(f"<{len(flags)}I", *flags)
            + body + pack(f"<{len(extensions)}H", *reversed(extensions)))


def unlz_slice(data, n):
    if len(data) == n:
        return data
    if len(data) == 1 and n:
        return data * n
    require(9 <= len(data) < n)
    tokens, body = unpack_from("<HH", data)
    groups = (tokens + 31) // 32
    p = 4 + 4 * groups
    end, extra = p + body, len(data)
    require(1 <= tokens <= n and tokens <= body <= 2 * tokens and end <= extra)
    flags = int.from_bytes(data[4:p], "little")
    require(flags >> tokens == 0)
    out = bytearray()
    for i in range(tokens):
        if (flags >> i) & 1:
            require(p + 2 <= end)
            code = u16(data, p)
            p += 2
            distance, length = code & 4095, (code >> 12) + 4
            if length == 19:
                extra -= 2
                require(extra >= end)
                length += u16(data, extra)
            require(0 < distance <= len(out) and len(out) + length <= n)
            out += (out[-distance:] * ((length + distance - 1) // distance))[:length]
        else:
            require(p < end and len(out) < n)
            out.append(data[p])
            p += 1
    require(end == p == extra and len(out) == n)
    return bytes(out)


def zigzag(value, width):
    signed = int.from_bytes((value % (1 << (width * 8))).to_bytes(width, "little"),
                            "little", signed=True)
    return 2 * signed if signed >= 0 else -2 * signed - 1


def numeric(data, width, budget):
    n = len(data)
    count, tail = divmod(n, width)
    if count < 2:
        return None
    per = SLICE // width
    groups = (count + 31) // 32
    anchors = (count + per - 1) // per
    fixed = 3 + width * (1 + anchors) + tail
    if fixed >= budget:
        return None
    fmt = {1: "B", 2: "H", 4: "I", 8: "Q"}[width]
    values = unpack_from(f"<{count}{fmt}", data)
    stride = (values[1] - values[0]) % (1 << (8 * width))
    ordinary = linear = 0
    for i in range(1, count):
        if i % per:
            d = values[i] - values[i - 1]
            ordinary |= zigzag(d, width)
            linear |= zigzag(d - stride, width)
            if fixed + min(ordinary, linear).bit_length() * 4 * groups >= budget:
                return None
    step = stride if linear.bit_length() < ordinary.bit_length() else 0
    bits = min(linear, ordinary).bit_length()
    result = bytearray([5, width, bits]) + step.to_bytes(width, "little")
    for i in range(0, count, per):
        result += values[i].to_bytes(width, "little")
    for base in range(0, count, 32):
        codes = [zigzag(values[i] - values[i - 1] - step, width) if i % per else 0
                 for i in range(base, min(base + 32, count))]
        for b in range(bits):
            result += pack("<I", sum(((v >> b) & 1) << j for j, v in enumerate(codes)))
    result += data[count * width:]
    return bytes(result)


def unnumeric(data, n):
    require(3 <= len(data) <= n)
    w, bits = data[1:3]
    require(w in (1, 2, 4, 8) and bits < w * 8 and n >= 2 * w)
    count, tail = divmod(n, w)
    per = SLICE // w
    p = 3 + w * (1 + (count + per - 1) // per)
    require(p + 4 * bits * ((count + 31) // 32) + tail == len(data))
    step = int.from_bytes(data[3:3 + w], "little")
    out = bytearray()
    for base in range(0, count, 32):
        planes = unpack_from(f"<{bits}I", data, p)
        p += bits * 4
        for j in range(32):
            i = base + j
            z = sum(((plane >> j) & 1) << b for b, plane in enumerate(planes))
            if i >= count:
                require(z == 0)
                continue
            if i % per == 0:
                require(z == 0)
                a = 3 + (i // per + 1) * w
                x = int.from_bytes(data[a:a + w], "little")
            else:
                x = (x + step + ((z >> 1) ^ -(z & 1))) % (1 << (w * 8))
            out += x.to_bytes(w, "little")
    return bytes(out) + data[p:]


def alternatives(data, best):
    n = len(data)
    if n < 8 or len(best) <= 2:
        return best
    for p in range(2, min(n // 2 + 1, len(best) - 1)):
        if data[p:p + 4] == data[:4] and data[n - p - 4:n - p] == data[-4:]:
            if data[p:] == data[:-p]:
                best = b"\4" + data[:p]
            break
    for w in (1, 2, 4, 8):
        candidate = numeric(data, w, len(best))
        if candidate:
            best = candidate
    if len(best) > 9:
        slices = [lz_slice(data[i:i + SLICE]) for i in range(0, BLOCK, SLICE)]
        payload = pack("<B4H", 3, *map(len, slices)) + b"".join(slices)
        if len(payload) < len(best):
            best = payload
    return best


def decode_block(data, n):
    require(1 <= n <= BLOCK and 2 <= len(data) <= n + 1)
    mode = data[0]
    if mode == 0:
        require(len(data) == n + 1)
        return data[1:]
    if mode == 1:
        require(len(data) == 2)
        return data[1:] * n
    if mode == 3:
        require(9 <= len(data) <= n)
        sizes = unpack_from("<4H", data, 1)
        require(9 + sum(sizes) == len(data))
        result = bytearray()
        p = 9
        for length in sizes:
            result += unlz_slice(data[p:p + length], min(SLICE, n - len(result)))
            p += length
        return bytes(result)
    if mode == 4:
        period = len(data) - 1
        require(2 <= period <= n // 2)
        return (data[1:] * ((n + period - 1) // period))[:n]
    if mode == 5:
        return unnumeric(data, n)
    require(mode == 2 and HEADER <= len(data) <= n)
    sizes = unpack_from("<4H", data, 1)
    mask = int.from_bytes(data[9:HEADER], "little")
    count = mask.bit_count()
    require(count >= 2 and len(data) == HEADER + count * 2 + sum(sizes))
    lookup = []
    p = HEADER
    for symbol in range(256):
        if (mask >> symbol) & 1:
            freq = unpack_from("<H", data, p)[0]
            p += 2
            require(0 < freq <= SCALE - len(lookup))
            lookup.extend([(symbol, len(lookup), freq)] * freq)
    require(len(lookup) == SCALE)
    out = bytearray()
    for size in sizes:
        expected = min(SLICE, n - len(out))
        out += decode_slice(data[p:p + size], expected, lookup)
        p += size
    require(len(out) == n and p == len(data))
    return bytes(out)


def encode(data, extra=True):
    blocks = []
    for i in range(0, len(data), BLOCK):
        item = data[i:i + BLOCK]
        base = encode_block(item)
        blocks.append(alternatives(item, base) if extra else base)
    offsets = [0]
    for block in blocks:
        offsets.append(offsets[-1] + len(block))
    return b"".join(blocks), offsets


def decode(payload, offsets, n):
    require(n >= 0 and len(offsets) == (n + BLOCK - 1) // BLOCK + 1)
    require(offsets[0] == 0 and offsets[-1] == len(payload))
    out = bytearray()
    for begin, end in zip(offsets, offsets[1:]):
        require(0 <= begin < end <= len(payload))
        out += decode_block(payload[begin:end], min(BLOCK, n - len(out)))
    require(len(out) == n)
    return bytes(out)


MAGIC = 0x31435347
VECTOR = bytes([0, 1, 2, 0, 0, 1, 2, 3, 1, 0, 3, 0, 0, 0, 1, 3, 0]) * 240 + b"Mica!"


def crc_frame(data):
    return data + pack("<I", crc32(data))


def wrap(raw, payload, offsets):
    header = pack("<11I", MAGIC, 0, len(raw), 0, 0, 0, 0, len(offsets) - 1, 0,
                  len(payload), crc32(raw))
    return crc_frame(header + pack(f"<{len(offsets)}I", *offsets) + payload)


def unwrap(frame):
    require(len(frame) >= 52 and crc32(frame[:-4]) == unpack_from("<I", frame, len(frame) - 4)[0])
    magic, mode, n, w, h, stride, channels, blocks, aux, size, checksum = unpack_from("<11I", frame)
    require(magic == MAGIC and not (mode | w | h | stride | channels | aux))
    require(n <= 64 << 20 and blocks == (n + BLOCK - 1) // BLOCK)
    start = 48 + 4 * blocks
    require(2 * blocks <= size <= n + blocks and start + size + 4 == len(frame))
    table = unpack_from(f"<{blocks + 1}I", frame, 44)
    raw = decode(frame[start:-4], table, n)
    require(crc32(raw) == checksum)
    return raw


def cases(rounds):
    rng = random.Random(5060)
    yield VECTOR
    for n in (0, 1, 2, 3, 7, 8, 13, 14, 15, 16, 17, 31, 32, 33, 63, 64, 65,
              127, 128, 129, 255, 256, 257, 511, 512, 1023, 1024, 2047, 2048,
              2049, 4095, 4096, 4097, 8191, 8192, 8193, 12287, 12288, 12289,
              16383, 16384, 16385, 32767, 32768, 32769):
        yield bytes([255]) * n
        yield rng.randbytes(n)
        yield bytes(x & 7 for x in rng.randbytes(n))
        yield bytes(i & 255 if i < 256 else 0 for i in range(n))
    period = rng.randbytes(251)
    yield (period * 66)[:BLOCK]
    words = [rng.randbytes(64) for _ in range(6)]
    yield b"".join(rng.choice(words) for _ in range(256))
    yield (bytes(SLICE) + rng.randbytes(SLICE) + b"XY" * 2048 + b"\xff" * SLICE) * 4
    yield b"".join(b'{"id":%d,"tag":"object","value":%d}\n' % (i, i % 19) for i in range(1200))
    for w in (1, 2, 4, 8):
        for stride in (0, 1, 17, -1):
            value = 251
            raw = bytearray()
            for _ in range((BLOCK + 17) // w):
                value = (value + stride + (0 if stride == 1 else rng.randrange(-2, 3))) % (1 << (8 * w))
                raw += value.to_bytes(w, "little")
            yield bytes(raw) + rng.randbytes(w - 1)
    for _ in range(rounds):
        n = rng.randrange(1, BLOCK * 2 + 1)
        data = bytearray()
        while len(data) < n:
            limit = rng.choice((1, 2, 3, 7, 15, 31, 96, 254, 256))
            alpha = rng.randrange(257)
            data.extend(v % limit if v < alpha else 0
                        for v in rng.randbytes(min(n - len(data), SLICE)))
        yield bytes(data)


def lz_block(body):
    return pack("<B4H", 3, len(body), 0, 0, 0) + body


def manual():
    # Valid noncanonical frames exercise overlap, a chain crossing a 32-token
    # boundary, a numeric tail, and independent entropy-only vectors.
    yield b"AB" * 32, lz_block(pack("<HHI2sHH", 3, 4, 4, b"AB", 0xf002, 43))
    yield b"X" * 129, lz_block(pack("<HHII", 33, 65, 0xfffffffe, 1) + b"X" + b"\1\0" * 32)
    yield pack("<35H", *range(35)) + b"!", b"\5\2\2" + pack("<HH", 1, 0) + bytes(16) + b"!"
    yield VECTOR, encode_block(VECTOR)
    yield b"xyz" * 32, b"\4xyz"


def change(data, pos, replacement):
    return data[:pos] + replacement + data[pos + len(replacement):]


def malformed():
    # Repair the outer CRC for malformed inner structures. The inner checksum
    # stays the checksum of the intended raw bytes.
    examples = list(manual())
    raw, ans = examples[3]
    size, start = len(ans), HEADER + 2 * int.from_bytes(ans[9:41], "little").bit_count()
    good = wrap(raw, ans, [0, size])
    yield good[:-1]
    yield good + b"\0"
    yield good[:-1] + bytes([good[-1] ^ 1])
    for pos, value in ((0, MAGIC ^ 4), (4, 37), (8, 0xffffffff), (12, 1), (28, 0),
                       (32, 1), (36, size - 1), (40, 0), (44, 1), (48, 0xffffffff)):
        yield crc_frame(change(good[:-4], pos, pack("<I", value)))
    for table in ([0, 0, 4], [0, 4, 4], [0, 0xffffffff, 4]):
        yield wrap(bytes(BLOCK + 1), b"\1\0\1\0", table)
    for corrupted in (b"\0x", b"\1", b"\1xy", b"\xffx", ans[:41],
                      change(ans, 9, bytes(32)), change(ans, 9, b"\xff" * 32),
                      change(ans, HEADER, pack("<HH", 0, 1441)),
                      change(ans, HEADER, b"\xff\xff"),
                      change(ans, HEADER, pack("<H", 959)),
                      change(ans, start, pack("<I", 32767)),
                      change(ans, start, pack("<I", 1 << 31)),
                      change(ans, 1, pack("<H", size - start - 2))[:-2],
                      change(ans, 1, pack("<H", size - start + 2)) + b"\0\0",
                      change(ans, 1, pack("<HH", size - start - 2, 2))):
        yield wrap(raw, corrupted, [0, len(corrupted)])
    raw, lz = examples[0]
    for pos, code in ((1, 65535), (9, 0), (9, 4), (11, 2), (11, 5), (13, 12),
                      (19, 0xf000), (19, 0xf003), (21, 65535), (21, 42)):
        yield wrap(raw, change(lz, pos, pack("<H", code)), [0, len(lz)])
    yield wrap(raw, b"\4a", [0, 2])
    yield wrap(raw, b"\4" + raw[:33], [0, 34])
    raw, numeric_data = examples[2]
    for pos, value in ((1, 0), (1, 3), (1, 255), (2, 0), (2, 16), (7, 1), (15, 8)):
        yield wrap(raw, change(numeric_data, pos, bytes([value])), [0, len(numeric_data)])


def query(process, op, data):
    if len(data) > 4 << 20:
        raise ValueError("test request exceeds the binary pipe limit")
    process.stdin.write(pack("<II", op, len(data)) + data)
    process.stdin.flush()
    header = process.stdout.read(8)
    if len(header) != 8:
        raise RuntimeError("test_cuda stopped before a complete response")
    rc, size = unpack_from("<II", header)
    if (rc and size) or size > 5 << 20:
        raise RuntimeError("invalid test_cuda response")
    reply = process.stdout.read(size)
    if len(reply) != size:
        raise RuntimeError("truncated test_cuda response")
    return None if rc else reply


def checked_match(actual, expected, stage, case):
    if actual != expected or sha256(actual).digest() != sha256(expected).digest():
        raise AssertionError(f"{stage} mismatch in case {case}")


def run(process, rounds):
    if sha256(encode_block(VECTOR)).hexdigest() != "d18cb1073e734d8c2719aa714f334e1cab0dd0ac9a1788a75b6e44abe6bb7637":
        raise AssertionError("rANS interoperability vector changed")
    counts = [0] * 6
    digest = sha256()
    total = 0
    for i, raw in enumerate(cases(rounds), 1):
        payload, table = encode(raw)
        for p in table[:-1]:
            counts[payload[p]] += 1
        expected = wrap(raw, payload, table)
        frame = query(process, 1, raw) if process else expected
        checked_match(frame, expected, "CUDA to reference frame", i)
        checked_match(unwrap(frame), raw, "reference decode", i)
        if process:
            checked_match(query(process, 2, expected), raw, "reference to CUDA", i)
        total += len(raw)
        digest.update(pack("<I", len(frame)) + frame)
    if not all(counts):
        raise AssertionError(f"uncovered mode: {counts}")
    for j, (raw, payload) in enumerate(manual(), 1):
        wire = wrap(raw, payload, [0, len(payload)])
        checked_match(unwrap(wire), raw, "manual reference vector", j)
        if process:
            checked_match(query(process, 2, wire), raw, "manual CUDA vector", j)
    for k, frame in enumerate(malformed(), 1):
        try:
            unwrap(frame)
        except ValueError:
            pass
        else:
            raise AssertionError(f"reference accepted malformed frame {k}")
        if process and query(process, 2, frame) is not None:
            raise AssertionError(f"CUDA accepted malformed frame {k}")
    print("CUDA + reference" if process else "reference only", i, "round trips,", total, "bytes,",
          j, "wire vectors,", k, "malformed frames rejected, blocks by mode", counts)
    print("SHA-256 of length-prefixed frames", digest.hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("test_cuda", nargs="?", help="test_cuda executable built with the --vectors pipe")
    parser.add_argument("--rounds", type=int, default=32)
    args = parser.parse_args()
    if not args.test_cuda:
        run(None, args.rounds)
        return
    with subprocess.Popen([args.test_cuda, "--vectors"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE) as process:
        try:
            run(process, args.rounds)
        finally:
            process.stdin.close()
        if process.wait(timeout=30):
            raise RuntimeError("test_cuda did not close the vector pipe normally")


if __name__ == "__main__":
    main()
