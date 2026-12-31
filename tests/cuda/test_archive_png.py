"""GSA1 PNG batch conformance. Generates all fixtures in a temporary directory."""
import argparse
from hashlib import sha256
from io import BytesIO
import json
import os
from pathlib import Path
import re
import random
from struct import pack, pack_into, unpack_from
import subprocess
import tempfile
import zipfile
import zlib

from backend import BUDGET, DEVICE, PACK
from test_source_exact import make_bmp

SIGNATURE = b"\x89PNG\r\n\x1a\n"


def run(*args, ok=True, budget=None, allow_zero_peak=False):
    command = [exe, *args]
    env = {**os.environ, "MICA_GPU": DEVICE}
    if budget is not None:
        env[BUDGET] = str(budget)
    result = subprocess.run(command, env=env,
                            capture_output=True, timeout=240)
    assert result.returncode == (0 if ok else 1), (args, result.returncode, result.stderr.decode())
    if ok and args[0] in {"pack", "unpack", "verify"}:
        match = re.search(rb"(\d+) / (\d+) B", result.stdout)
        assert match, result.stdout
        peak, limit = map(int, match.groups())
        assert (0 <= peak if allow_zero_peak else 0 < peak) and peak <= limit and (budget is None or limit <= budget << 20)
    return result.stdout


def chunk(name, payload):
    return pack(">I", len(payload)) + name + payload + pack(">I", zlib.crc32(name + payload))


def png(depth, color, w=257, h=129, level=0, bad=False):
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color]
    width = (w * channels * depth + 7) // 8
    header = chunk(b"IHDR", pack(">2I5B", w, h, depth, color, 0, 0, 0))
    palette = b""
    if color == 3:
        palette = (chunk(b"PLTE", bytes(v for i in range(1 << depth) for v in (i, i, 255 - i)))
                   + chunk(b"tRNS", bytes(i for i in range(1 << depth))))
    # Nonzero unused low bits in the final byte are part of the file contract.
    rows = b"".join(b"\0" + bytes(((x & 63) + (y % 17) * 3 + x * y % 5) & 255
                                  for x in range(width)) for y in range(h))
    stream = zlib.compress(rows, level)
    if bad:
        stream = stream[:-1] + bytes([stream[-1] ^ 1])
    cuts = sorted((0, 1, 3, 3, 10, len(stream) // 2, len(stream) - 2, len(stream) - 1, len(stream)))
    return (SIGNATURE + header + palette + chunk(b"tEXt", b"Label\0Preceding text")
            + b"".join(chunk(b"IDAT", stream[a:b]) for a, b in zip(cuts, cuts[1:]))
            + chunk(b"tEXt", b"Label\0Following text") + chunk(b"IEND", b""))


def altered(original):
    # Test the inner directory and exact replay independently of the outer
    # batch and index checksums. The original per-member hashes remain intact.
    length = unpack_from("<Q", original, len(original) - 48)[0]
    start = len(original) - 48 - length
    assert unpack_from("<II", original, start) == (1, 1)
    assert original[8:12] == b"GPB1"
    count = unpack_from("<I", original, 12)[0]
    first = 16 + count * 4
    shell, recipe = unpack_from("<II", original, first)
    raster = first + 8 + shell + recipe
    assert original[raster:raster + 4] == b"GSC1"
    for offset, value in ((8, 0), (12, count + 1), (16, 0xffffffff), (first, 0),
                          (first + 4, 0xffffffff), (first + 8, 0), (first + 16, 0xffffffff),
                          (first + 8 + shell, 0), (raster + 8, 1)):
        changed = bytearray(original)
        pack_into("<I", changed, offset, value)
        changed[start + 16:start + 48] = sha256(changed[8:start]).digest()
        changed[-40:-8] = sha256(changed[start:-48]).digest()
        yield changed


def check(folder):
    source = folder / "sources"
    source.mkdir()
    files = {f"c{c}d{d}.png": png(d, c)
             for c, d in ((0, 1), (0, 2), (0, 4), (0, 8), (2, 8), (3, 1),
                          (3, 2), (3, 4), (3, 8), (4, 8), (6, 8))}
    regular = set(files)
    # These inputs must restore exactly even though the PNG codec skips them.
    files["tiny.png"] = png(8, 6, 3, 4, 9)
    files["unsupported.png"] = png(16, 2, 33, 55)
    files["wrong-adler.png"] = png(8, 2, 127, 39, bad=True)
    for name, payload in files.items():
        (source / name).write_bytes(payload)
    output = folder / "images.gsa"
    run("pack", PACK, "--jobs", "5", output, source)
    run("verify", output)
    info = json.loads(run("info", output))
    assert info["blocks"] == 1 and len(info["entries"]) == len(files)
    assert info["packed"] == output.stat().st_size < info["original"]
    for row in info["entries"]:
        name = row["path"]
        assert row["sha256"] == sha256(files[name]).hexdigest()
        if name in regular:
            assert row["kind"] == "GSC1-PNG" and row["stored"] < row["size"], row
        else:
            assert row["kind"] == "store", row
    restored = folder / "restored"
    run("unpack", "--jobs", "8", output, restored)
    for name, payload in files.items():
        assert (restored / name).read_bytes() == payload
    run("unpack", output, folder / "single", "c3d2.png")
    assert (folder / "single/c3d2.png").read_bytes() == files["c3d2.png"]
    assert len(list((folder / "single").iterdir())) == 1
    broken = folder / "broken.gsa"
    for count, candidate in enumerate(altered(output.read_bytes()), 1):
        broken.write_bytes(candidate)
        run("unpack", broken, folder / "invalid", ok=False)
        assert not (folder / "invalid").exists()
    assert not list(folder.rglob(".shpack.*"))
    print("PNG inputs", len(files), "specialized", len(regular), "malformed archives rejected", count)


def mixed(folder):
    source = folder / "mixed"
    source.mkdir()
    # A profitable bitmap has its own complete BMP1 batch. A ZIP with
    # nested bytes and a preceding GSA1 package exercise ordinary bytes
    # alongside the independent BMP recipe and profitable/tiny PNGs.
    bitmap = (pack("<2sI4xI", b"BM", 54 + 768, 54)
              + pack("<IiiHH24x", 40, 16, 16, 1, 24) + bytes(range(256)) * 3)
    stream = BytesIO()
    with zipfile.ZipFile(stream, "w") as nested:
        nested.writestr("sub/data.txt", b"Mica\0payload\n" * 80, compress_type=zipfile.ZIP_DEFLATED)
    files = {"bitmap.bmp": bitmap, "nested.zip": stream.getvalue(),
             "archive.gsa": (folder / "images.gsa").read_bytes(),
             "settings.json": b'{"title": "Mica"}\n', "opaque.png": b"not a container"}
    for i in range(33):
        files[f"indexed{i}.png"] = png(4, 3, 79 + i, 65)
        files[f"tiny{i}.png"] = png(8, 6, 2, 3, 9)
    for path, data in files.items():
        (source / path).write_bytes(data)
    archive = folder / "mixed.gsa"
    run("pack", PACK, "--jobs", "5", archive, source)
    info = json.loads(run("info", archive))
    kinds = {row["path"]: row["kind"] for row in info["entries"]}
    assert info["blocks"] >= 3 and len(kinds) == len(files)
    assert kinds["bitmap.bmp"] == "GSC1-BMP"
    assert kinds["opaque.png"] in ("CPU-ZSTD","CPU-STORE","CPU-ZSTD+STORE")
    assert kinds["indexed0.png"] == "GSC1-PNG" and kinds["tiny0.png"] == "store"
    records = {row["path"]: row for row in info["entries"]}
    assert records["bitmap.bmp"]["stored"] < len(bitmap)
    for key,payload in files.items():
        assert records[key]["sha256"] == sha256(payload).hexdigest()
    run("verify", archive)
    run("unpack", archive, folder / "mixed-out")
    for key, payload in files.items():
        assert (folder / "mixed-out" / key).read_bytes() == payload
    print("Mixed regular and PNG members", len(files))


def limits(folder):
    path = folder / "many"
    path.mkdir()
    source = png(8, 6, 33, 16)
    for i in range(513):
        (path / f"{i:03d}.png").write_bytes(source)
    packed = folder / "many.gsa"
    run("pack", PACK, packed, path)
    assert json.loads(run("info", packed))["blocks"] == 2
    w, h = 5461, 1600
    # Four streams of 25 MiB of filtered rows must split even on a large GPU.
    compressor = zlib.compressobj(1)
    stream = b"".join(compressor.compress(bytes(w * 3 + 1)) for _ in range(h)) + compressor.flush()
    image = (SIGNATURE + chunk(b"IHDR", pack(">2I5B", w, h, 8, 2, 0, 0, 0))
             + chunk(b"IDAT", stream) + chunk(b"IEND", b""))
    images = [folder / f"{i}.png" for i in range(4)]
    for path in images:
        path.write_bytes(image)
    packed = folder / "rows.gsa"
    run("pack", PACK, packed, *images)
    assert 2 <= json.loads(run("info", packed))["blocks"] <= 4
    run("verify", packed)
    print("PNG batch limits passed")


def huffman_image(width, height, channels, value):
    # One-bit symbols in a DEFLATE literal stream give genuine raster records
    # without having to keep 96 MiB of raw scanlines in the Python test.
    color = {1: 0, 2: 4, 3: 2, 4: 6}[channels]
    compressor = zlib.compressobj(1, strategy=zlib.Z_HUFFMAN_ONLY)
    row = b"\0" + bytes([value]) * (width * channels)
    stream = b"".join(compressor.compress(row) for _ in range(height)) + compressor.flush()
    return (SIGNATURE + chunk(b"IHDR", pack(">2I5B", width, height, 8, color, 0, 0, 0))
            + chunk(b"IDAT", stream[:5]) + chunk(b"IDAT", stream[5:]) + chunk(b"IEND", b""))


def merge_batches(data):
    # Even a small card can exercise a larger writer's layout. A GPB1 batch
    # has no dependencies between images, so existing records can be regrouped
    # without altering the pixel frames, recipes or file hashes.
    size = unpack_from("<Q", data, len(data) - 48)[0]
    index = data[-48 - size:-48]
    count = unpack_from("<I", index)[0]
    lengths, records = [], []
    offset, total = 8, 0
    for i in range(count):
        mode, raw, stored = unpack_from("<III", index, 4 + i * 44)
        assert mode == 1 and data[offset:offset + 4] == b"GPB1"
        n = unpack_from("<I", data, offset + 4)[0]
        lengths.extend(unpack_from(f"<{n}I", data, offset + 8))
        records.append(data[offset + 8 + n * 4:offset + stored])
        offset += stored
        total += raw
    payload = (b"GPB1" + pack("<I", len(lengths)) + pack(f"<{len(lengths)}I", *lengths)
               + b"".join(records))
    index = (pack("<IIII", 1, 1, total, len(payload)) + sha256(payload).digest()
             + index[4 + count * 44:])
    return data[:8] + payload + index + pack("<Q", len(index)) + sha256(index).digest() + data[-8:]


def memory(folder):
    for label, dimensions in (("single", [(5461, 6144, 3)]),
                              ("group", [(5461, 1536, 3), (16383, 1536, 1),
                                         (8191, 1536, 2), (4095, 1536, 4)])):
        src = folder / ("memory-" + label)
        src.mkdir()
        for i, shape in enumerate(dimensions):
            (src / f"{i}.png").write_bytes(huffman_image(*shape, i * 4))
        package = folder / (label + ".gsa")
        summary = run("pack", PACK, package, src)
        limit = int(re.search(rb"/ (\d+) B", summary)[1])
        info = json.loads(run("info", package))
        if label == "single" and limit < 2432 << 20:
            # The compact writer may intentionally use a byte frame here.
            run("verify", package)
            continue
        assert all(e["kind"] == "GSC1-PNG" for e in info["entries"])
        if info["blocks"] > 1:
            merged = folder / "regrouped.gsa"
            merged.write_bytes(merge_batches(package.read_bytes()))
            package = merged
        assert json.loads(run("info", package))["blocks"] == 1
        for budget in (1536, 1024):
            out = folder / f"{label}-{budget}"
            run("unpack", package, out, budget=budget)
            for p in src.iterdir():
                assert p.read_bytes() == (out / p.name).read_bytes()
            compact = folder / f"{label}-{budget}.gsa"
            run("pack", PACK, compact, src, budget=budget)
            run("verify", compact)
            info = json.loads(run("info", compact))
            if label == "group":
                assert info["blocks"] >= (4 if budget == 1024 else 2)
        failed = folder / (label + "-failed")
        run("unpack", package, failed, ok=False, budget=32)
        assert not failed.exists() and not list(folder.glob(".shpack.*"))
        print("Cross-budget PNG replay passed:", label)


def bmps(folder):
    src=folder/"bmp-mixed"
    src.mkdir()
    valid24=make_bmp(513,129,24)
    valid32=make_bmp(517,-137,32)
    bad=bytearray(valid32)
    pack_into("<I",bad,30,3)  # unsupported BI_BITFIELDS, ordinary exact source
    files={
        "padded-bottom.bmp":valid24,
        "alpha-top.bmp":valid32,
        "small.bmp":make_bmp(1,-1,24),
        "unsupported.bmp":bytes(bad),
        "image.png":png(8,2,w=129,h=91),
        "text.txt":b"ordinary bytes"*80,
        "empty.bin":b"",
    }
    for name,data in files.items():(src/name).write_bytes(data)
    for preset,flags in (("default",()),("fast",("--fast",))):
        archive=folder/(f"bmp-{preset}.gsa")
        restored=folder/(f"bmp-{preset}-restore")
        run("pack",PACK,*flags,"--jobs","3",archive,src)
        info=json.loads(run("info",archive))
        rows={e["path"]:e for e in info["entries"]}
        for name,original in files.items():
            assert rows[name]["sha256"]==sha256(original).hexdigest()
        for name in ("padded-bottom.bmp","alpha-top.bmp"):
            assert rows[name]["kind"]=="GSC1-BMP" and rows[name]["stored"]<rows[name]["size"],rows[name]
        for name in ("small.bmp","unsupported.bmp","text.txt"):
            assert rows[name]["kind"] in ("CPU-ZSTD","CPU-STORE","CPU-ZSTD+STORE"),rows[name]
        run("verify",archive)
        run("unpack",archive,restored)
        for name,data in files.items():
            assert (restored/name).read_bytes()==data
        original=archive.read_bytes()
        length=unpack_from("<Q",original,len(original)-48)[0]
        index=len(original)-48-length
        wire=8
        for batch in range(unpack_from("<I",original,index)[0]):
            at=index+4+batch*44
            kind,raw,stored=unpack_from("<III",original,at)
            if kind==2:
                assert original[wire:wire+8]==b"GSC1BMP1"
                for offset in (wire+36,wire+68,wire+stored-1):
                    # Rehash the outer batch/index to test the independent
                    # BMP original digest, recipe bounds and original bytes.
                    changed=bytearray(original)
                    changed[offset]^=1
                    changed[at+12:at+44]=sha256(changed[wire:wire+stored]).digest()
                    changed[-40:-8]=sha256(changed[index:-48]).digest()
                    broken=folder/"bmp-corrupt.gsa"
                    broken.write_bytes(changed)
                    run("verify",broken,ok=False)
                    dest=folder/"bmp-failed"
                    run("unpack",broken,dest,ok=False)
                    assert not dest.exists()
                break
            wire+=stored
        else:raise AssertionError("No BMP1 recipe block found")
    print("GSA1 BMP recipes: specialized both presets, exact SHA-256, ordinary fallback and corruption rejected")


def large_bmps(folder):
    src=folder/"large-bmp"
    src.mkdir()
    # The first source is bigger than the ordinary archive block cap;
    # the second has deliberately incompressible samples and padding.
    good=make_bmp(3073,3800,24)
    bad=bytearray(make_bmp(3073,-3000,32))
    assert len(good)>32<<20 and len(bad)>32<<20
    offset=unpack_from("<I",bad,10)[0]
    raster=unpack_from("<I",bad,34)[0]
    bad[offset:offset+raster]=random.Random(20270101).randbytes(raster)
    (src/"large-recipe.bmp").write_bytes(good)
    (src/"large-random.bmp").write_bytes(bad)
    (src/"ordinary.txt").write_bytes(b"ordinary")
    package=folder/"large-bmp.gsa"
    run("pack",PACK,"--jobs","3",package,src)
    rows={e["path"]:e for e in json.loads(run("info",package))["entries"]}
    assert rows["large-recipe.bmp"]["kind"]=="GSC1-BMP",rows["large-recipe.bmp"]
    assert rows["large-random.bmp"]["kind"]=="store-BMP",rows["large-random.bmp"]
    assert rows["large-random.bmp"]["stored"]==len(bad)+68
    run("verify",package)
    dest=folder/"large-bmp-out"
    run("unpack",package,dest)
    for name in rows:
        assert (dest/name).read_bytes()==(src/name).read_bytes()
    selected=folder/"large-bmp-selected"
    run("unpack",package,selected,"large-random.bmp",allow_zero_peak=True)
    assert (selected/"large-random.bmp").read_bytes()==bad
    print("GSA1 large BMP: whole-file recipe and stored fallback above 32MiB, exact restoration")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shpack", type=Path)
    parser.add_argument("--large", action="store_true")
    parser.add_argument("--work", type=Path)
    args = parser.parse_args()
    exe = args.shpack.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="gpb-", dir=args.work) as tmp:
        root = Path(tmp)
        check(root)
        mixed(root)
        bmps(root)
        if args.large:
            large_bmps(root)
            limits(root)
            memory(root)
