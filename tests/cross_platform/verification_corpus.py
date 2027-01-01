"""Generate paired, deterministic GSA/GSC verification and progress fixtures.

    python verification_corpus.py build/corpus
    mica pack --backend cpu --jobs 8 build/late.gsa build/corpus/late
    python verification_corpus.py build/corpus --order late --record build/late.gsa --mica mica
    python verification_corpus.py build/images --images-only
    python verification_corpus.py build/bitmaps --types bmp
    python verification_corpus.py build/smoke --quick

Use a fresh destination. Each default input is about 118 MiB. Manifests
are siblings of the input directories, never packed. Pass --images-only
for GSC batches or --types png bmp to generate just those two groups.
The paired trees contain the same paths and the same multiset of originals.
Only selected slots within a format exchange contents. Generation order,
filename order and GSA index order are different. Only --record supplies
actual archive order, using mica list. The zero-based gsaIndex includes
directory entries. The one-based gsaFileOrdinal excludes them. An index
match does not verify the archived contents. Run mica verify separately.

Python standard library plus the project's own synthetic JPEG fixture.
No downloads or external encoders. Compare hashes across zlib versions
before interpreting timings on separately generated data.
"""

import argparse
import hashlib
import json
from pathlib import Path
import random
from struct import pack
import subprocess
import sys
import zlib


COUNTS = {"docs": 32, "jpeg": 16, "png": 88, "tiff": 32, "bmp": 96}
PATTERNS = ("gradient", "tiles", "noise", "stripes")
# The first objects in each group are the heavy originals for the early input.
# Tuple values are width, height, channels, pattern. BMP channel four is X.
HEAVY = {
    "png": [(2048, 1536, 3, "gradient"), (2049, 1440, 3, "noise"),
            (1600, 1200, 4, "tiles")],
    "tiff": [(1729, 1366, 3, "gradient"), (1728, 1248, 3, "noise")],
    "bmp": [(2049, 1536, 3, "tiles"), (2047, 1440, 4, "gradient"),
            (2561, 1600, 3, "noise"), (1921, 1350, 4, "stripes")],
}


def noise(seed, size):
    return random.Random(seed).getrandbits(size * 8).to_bytes(size, "little")


def pixels(w, h, channels, pattern, seed):
    if pattern == "noise":
        return noise(seed, w * h * channels)
    palette = b"".join(bytes(((x + seed) % 256, (x * 3 + seed) % 256,
                              (x * 7 + seed) % 256, 255))[:channels]
                       for x in range(256))
    if pattern == "tiles":
        palette = b"".join(palette[x:x + channels] * 16
                           for x in range(0, len(palette), 16 * channels))
    line = palette * (2 + w // 256)
    rows = []
    for y in range(h):
        shift = (y // 16 * 16 if pattern == "tiles" else y) % 256 * channels
        if pattern == "stripes":
            rows.append(line[shift:shift + channels] * w)
        else:
            rows.append(line[shift:shift + w * channels])
    return b"".join(rows)


def bmp(w, h, channels, data, i):
    row = w * channels
    padding = -row % 4
    if padding:
        data = b"".join(data[y:y + row] + bytes([(i + y) % 256]) * padding
                        for y in range(0, len(data), row))
    top_down = i % 3 == 1
    header = pack("<2sIHHIIiiHHIIiiII", b"BM", len(data) + 54, 0, 0, 54, 40,
                  w, -h if top_down else h, 1, 8 * channels, 0, len(data),
                  2835, 2835, 0, 0)
    return header + data, dict(bpp=8 * channels, rowPadding=padding, topDown=top_down)


def tiff(w, h, data, i):
    endian = "<" if i % 4 < 2 else ">"
    compressed = i % 2 == 0
    if compressed:
        data = zlib.compress(data, 6)
    # Classic RGB8, one contiguous strip, both byte orders. BitsPerSample and
    # the shared resolution rational follow the directory and next-IFD link.
    tail = 8 + 2 + 14 * 12 + 4
    tags = [(256, 4, 1, w), (257, 4, 1, h), (258, 3, 3, tail),
            (259, 3, 1, 8 if compressed else 1), (262, 3, 1, 2),
            (273, 4, 1, tail + 14), (274, 3, 1, 1), (277, 3, 1, 3),
            (278, 4, 1, h), (279, 4, 1, len(data)), (282, 5, 1, tail + 6),
            (283, 5, 1, tail + 6), (284, 3, 1, 1), (296, 3, 1, 2)]
    head = bytearray(b"II" if endian == "<" else b"MM")
    head.extend(pack(endian + "HIH", 42, 8, len(tags)))
    for tag, kind, count, value in tags:
        field = "H2x" if kind == 3 and count == 1 else "I"
        head.extend(pack(endian + "HHI" + field, tag, kind, count, value))
    head.extend(pack(endian + "IHHHII", 0, 8, 8, 8, 96, 1))
    return bytes(head) + data, dict(byteOrder=head[:2].decode(),
                                    compression="deflate" if compressed else "none")


def png_chunk(tag, payload):
    return pack(">I", len(payload)) + tag + payload + pack(">I", zlib.crc32(tag + payload))


def stored_blocks(data, count):
    # zlib stream with an exact number of byte-aligned stored DEFLATE blocks.
    out = bytearray(b"\x78\x01")
    for i in range(count):
        chunk = data[i * len(data) // count:(i + 1) * len(data) // count]
        n = len(chunk)
        out.extend(pack("<BHH", int(i + 1 == count), n, n ^ 0xffff))
        out.extend(chunk)
    out.extend(pack(">I", zlib.adler32(data)))
    return bytes(out)


def filtered_rows(w, h, channels, data, mode):
    stride = w * channels
    prev = bytes(stride)
    out = bytearray()
    for y in range(h):
        row = data[y * stride:(y + 1) * stride]
        f = y % 5 if mode == "mixed" else mode
        out.append(f)
        if f == 0:
            out.extend(row)
        elif f == 1:
            out.extend(row[:channels])
            out.extend((x - a) & 255 for x, a in zip(row[channels:], row))
        elif f == 2:
            out.extend((x - b) & 255 for x, b in zip(row, prev))
        else:
            for j, x in enumerate(row):
                a = row[j - channels] if j >= channels else 0
                b = prev[j]
                if f == 3:
                    predict = (a + b) // 2
                else:
                    c = prev[j - channels] if j >= channels else 0
                    pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                    predict = a if pa <= min(pb, pc) else b if pb <= pc else c
                out.append((x - predict) & 255)
        prev = row
    return bytes(out)


def png(w, h, channels, data, i):
    mode = 0 if i <= 5 else (0, 1, 2, 3, 4, "mixed")[i % 6]
    level = (0, 6, 0, 0, 0)[i - 1] if i <= 5 else (0, 1, 3, 6, 9)[i % 5]
    rows = filtered_rows(w, h, channels, data, mode)
    # Independent stressors. Many IDAT chunks need not mean many DEFLATE blocks.
    blocks = 8193 if i == 5 else None
    stream = stored_blocks(rows, blocks) if blocks else zlib.compress(rows, level)
    chunks = 65537 if i == 4 else min(len(stream), (1, 2, 7, 17)[i % 4])
    head = pack(">IIBBBBB", w, h, 8, 6 if channels == 4 else 2, 0, 0, 0)
    out = bytearray(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", head))
    for j in range(chunks):
        part = stream[j * len(stream) // chunks:(j + 1) * len(stream) // chunks]
        out.extend(png_chunk(b"IDAT", part))
    out.extend(png_chunk(b"IEND", b""))
    return bytes(out), dict(channels=channels, level=level, rowFilter=mode,
                            idatChunks=chunks, explicitStoredBlocks=blocks)


def document(i):
    if i == 1:
        return "txt", b""
    if i % 4 == 0:
        return "bin", noise(1200 + i, 1024 * 1024 + i * 1777)
    if i % 4 == 1:
        return "csv", ("id,value\n" + "".join(f"{i}-{n},{n * i}\n" for n in range(2000))).encode()
    if i % 4 == 2:
        return "json", json.dumps({"id": i, "values": list(range(i * 250))}).encode()
    return "txt", (f"样本 {i} · Мика · verification\n" * (3500 + i)).encode()


def original(kind, i):
    if kind == "docs":
        suffix, data = document(i)
        return suffix, data, {}
    if kind == "jpeg":
        from test_common_sources import FIXTURES
        jpeg = FIXTURES["same.JPEG"]
        comment = f"synthetic fixture {i}\n".encode() * i
        data = jpeg[:2] + b"\xff\xfe" + pack(">H", len(comment) + 2) + comment + jpeg[2:]
        return "jpg", data, dict(width=256, height=256, pattern="same.JPEG + COM metadata")
    if i <= len(HEAVY[kind]):
        w, h, channels, pattern = HEAVY[kind][i - 1]
    else:
        w, h = 161 + i * 37 % 300, 103 + i * 19 % 176
        channels = 4 if kind != "tiff" and i % 3 == 0 else 3
        pattern = PATTERNS[i % 4]
        if kind == "png" and i in (4, 5):
            w, h = 257, 129
    data = pixels(w, h, channels, pattern, i * 17)
    if kind == "tiff":
        data, meta = tiff(w, h, data, i)
    elif kind == "bmp":
        data, meta = bmp(w, h, channels, data, i)
    else:
        data, meta = png(w, h, channels, data, i)
    return kind, data, dict(width=w, height=h, pattern=pattern, **meta)


def slots(kind, types, order):
    count = COUNTS[kind]
    mapping = list(range(count + 1))
    if order == "early" or kind not in HEAVY:
        return mapping
    targets = list(range(count - len(HEAVY[kind]) + 1, count + 1))
    if kind == "bmp":
        # GSA normally groups BMP after all other files. Aim at file 198
        # and entry 198 (including directories) if the subset permits it.
        pivot = 198 - sum(COUNTS[k] for k in types if k != "bmp")
        dirs = len(types) + int("docs" in types)
        if 4 < pivot - dirs and pivot < count:
            targets = [pivot - dirs, pivot - 1, pivot, pivot + 1]
    for i, target in enumerate(targets, 1):
        mapping[i], mapping[target] = mapping[target], mapping[i]
    return mapping


def save(path, obj):
    with path.open("x", encoding="utf-8", newline="\n") as f:
        json.dump(obj, f, ensure_ascii=False, indent=2)
        f.write("\n")


def generate(root, types, orders):
    root.mkdir(parents=True, exist_ok=True)
    dirs = types + (["docs/空目录"] if "docs" in types else [])
    for order in orders:
        (root / order).mkdir()
        for directory in dirs:
            (root / order / directory).mkdir()
    if "jpeg" in types:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cuda"))
    entries = {order: [] for order in orders}
    seen = set()
    total = 0
    for kind in types:
        positions = {order: slots(kind, types, order) for order in orders}
        for i in range(1, COUNTS[kind] + 1):
            suffix, data, meta = original(kind, i)
            digest = hashlib.sha256(data).hexdigest()
            if digest in seen:
                raise ValueError(f"unexpected duplicate {kind} {i}")
            seen.add(digest)
            total += len(data)
            for order in orders:
                name = f"{kind}/{positions[order][i]:03}.{suffix}"
                (root / order / name).write_bytes(data)
                entries[order].append(dict(path=name, sourceId=f"{kind}-{i:03}",
                                           generationOrdinal=len(seen), type=kind, bytes=len(data),
                                           sha256=digest, heavy=i <= len(HEAVY.get(kind, ())), **meta))
    for order in orders:
        manifest = dict(order=order, directories=dirs, files=len(seen), bytes=total,
                        counts={k: COUNTS[k] for k in types}, zlib=zlib.ZLIB_RUNTIME_VERSION,
                        entries=entries[order])
        save(root / f"{order}.manifest.json", manifest)
        print(f"{root / order}  {len(seen)} files  {total} bytes  {total / (1 << 20):.2f} MiB")


def generate_quick(root):
    """Small standalone regression tree. All timestamps inside archives are fixed."""
    from gzip import GzipFile
    from io import BytesIO
    from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

    seed = 0x4D494341  # ASCII MICA
    dest = root / "quick"
    manifest = root / "quick.manifest.json"
    if manifest.exists():
        raise FileExistsError(manifest)
    dest.mkdir(parents=True)
    (dest / "docs/nested/empty").mkdir(parents=True)
    entries = []
    counts = {}

    def put(path, kind, data, **meta):
        out = dest / path
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(data)
        counts[kind] = counts.get(kind, 0) + 1
        entries.append(dict(path=path, type=kind, generationOrdinal=len(entries) + 1,
                            bytes=len(data), sha256=hashlib.sha256(data).hexdigest(), **meta))

    # Two cycles through all five filters plus mixed rows. Two more PNGs
    # differ in a single RGB sample, with exactly the same encoding settings.
    for i in range(12):
        w, h, c = 241 + 3 * i, 145 + i, 3 + i % 2
        pattern = PATTERNS[i % 4]
        data = pixels(w, h, c, pattern, seed + i)
        image, info = png(w, h, c, data, i + 6)
        put(f"images/png/{i:02}.png", "png", image, width=w, height=h, pattern=pattern, **info)
    w, h = 259, 147
    pair = bytearray(pixels(w, h, 3, "gradient", seed))
    for tag in ("a", "b"):
        image, info = png(w, h, 3, pair, 8)
        put(f"images/png/pair-{tag}.png", "png", image, width=w, height=h,
            pattern="one-sample difference", **info)
        pair[len(pair) // 2] ^= 1

    for i in range(8):
        w, h, c = 397 + i, 217 + i, 3 if i < 4 else 4
        pattern = PATTERNS[i % 4]
        data = pixels(w, h, c, pattern, seed + 20 + i)
        image, info = bmp(w, h, c, data, i)
        put(f"images/bmp/{i:02}.bmp", "bmp", image, width=w, height=h, pattern=pattern, **info)
    for i in range(4):
        w, h = 353 + i, 187 + i
        pattern = PATTERNS[i]
        data = pixels(w, h, 3, pattern, seed + 40 + i)
        image, info = tiff(w, h, data, i)
        put(f"images/tiff/{i:02}.tiff", "tiff", image, width=w, height=h, pattern=pattern, **info)
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cuda"))
    for i in (1, 2):
        _, image, info = original("jpeg", i)
        put(f"images/jpeg/{i:02}.jpg", "jpeg", image, **info)

    text = ("Quick verification · 原件一致性\n" * 2048).encode()
    put("docs/readme.txt", "txt", text)
    put("docs/nested/copy.txt", "txt", text, identicalTo="docs/readme.txt")
    put("docs/nested/empty.txt", "txt", b"")
    put("docs/data.csv", "csv", document(5)[1])

    buf = BytesIO()
    with GzipFile(filename="", mode="wb", fileobj=buf, compresslevel=6, mtime=0) as gz:
        gz.write(text)
    put("compressed/readme.txt.gz", "gzip", buf.getvalue())
    buf = BytesIO()
    with ZipFile(buf, "w") as archive:
        for name, data in [("readme.txt", text), ("nested/data.bin", noise(seed, 256 * 1024))]:
            member = ZipInfo(name, date_time=(2000, 1, 1, 0, 0, 0))
            member.create_system = 0
            archive.writestr(member, data, compress_type=ZIP_DEFLATED, compresslevel=6)
    put("compressed/samples.zip", "zip", buf.getvalue())

    dirs = sorted(p.relative_to(dest).as_posix() for p in dest.rglob("*") if p.is_dir())
    total = sum(e["bytes"] for e in entries)
    save(manifest, dict(version=1, seed=seed, order="quick", directories=dirs,
                        files=len(entries), bytes=total, counts=counts, entries=entries))
    print(f"{dest}  quick v1  seed={seed}  {len(entries)} files  {total} bytes  "
          f"{total / (1 << 20):.2f} MiB")


def record(root, order, mica, archive):
    manifest = json.loads((root / f"{order}.manifest.json").read_text(encoding="utf-8"))
    actual = json.loads(subprocess.check_output([mica, "list", "--json", str(archive)]))
    files = {e["path"]: e for e in manifest["entries"]}
    dirs = set(manifest["directories"])
    entries = []
    ordinal = 0
    for index, e in enumerate(actual["entries"]):
        path = e["path"]
        if e["kind"] == "dir":
            dirs.remove(path)
            info = dict(path=path, gsaFileOrdinal=None)
        else:
            info = files.pop(path)
            if info["sha256"] != e["sha256"] or info["bytes"] != e["size"]:
                raise ValueError(f"archive does not match manifest at {path}")
            ordinal += 1
            info["gsaFileOrdinal"] = ordinal
        entries.append(dict(**info, gsaIndex=index, gsaKind=e["kind"]))
    if files or dirs:
        raise ValueError("missing archive members")
    manifest.update(entries=entries, contentVerified=False, indexSha256=actual["indexSha256"])
    out = root / f"{order}.{actual['indexSha256'][:16]}.gsa-order.json"
    if out.exists():
        if json.loads(out.read_text(encoding="utf-8")) != manifest:
            raise ValueError(f"existing record differs at {out}")
    else:
        save(out, manifest)
    print(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("root", type=Path)
    parser.add_argument("--order", choices=("early", "late", "both"), default="both")
    select = parser.add_mutually_exclusive_group()
    select.add_argument("--quick", action="store_true",
                        help="write a small mixed regression tree and quick.manifest.json only")
    select.add_argument("--images-only", action="store_true")
    select.add_argument("--types", nargs="+", choices=COUNTS)
    parser.add_argument("--record", type=Path, metavar="ARCHIVE", help="record existing GSA order only")
    parser.add_argument("--mica", default="mica", help="executable for --record")
    args = parser.parse_args()
    if args.quick:
        if args.record or args.order != "both":
            parser.error("--quick generates its own single tree without --record or --order")
        generate_quick(args.root)
    elif args.record:
        if args.order == "both" or args.images_only or args.types:
            parser.error("--record requires --order early or --order late and existing manifests")
        record(args.root, args.order, args.mica, args.record)
    else:
        types = [k for k in COUNTS if (not args.types or k in args.types)
                 and not (args.images_only and k == "docs")]
        orders = ("early", "late") if args.order == "both" else (args.order,)
        generate(args.root, types, orders)


if __name__ == "__main__":
    main()
