"""Regression tests for PNG profile matching, size guards and SHPACK optimization.

Set SHPACK_CLI to test a development build. Supply --legacy /path/to/shpack-1.1
to exercise real 1.1 IMG1 records and archive members named .DS_Store.
"""
import argparse
import json
import os
import random
import struct
import tempfile
import zlib
from pathlib import Path

from test_parity import PACK, call, digest


def chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data
            + struct.pack(">I", zlib.crc32(tag + data)))


def png(seed, level, strategy):
    # Smooth colour with a little noise. Both memory levels produce plausible,
    # different streams. Preserve metadata and original 64 KiB IDAT boundaries.
    w, h = 384, 320
    rng = random.Random(seed)
    raw = b"".join(b"\0" + bytes((c + rng.randrange(8)) & 255
                                  for x in range(w) for c in (x, y, x + y))
                   for y in range(h))
    z = zlib.compressobj(level, zlib.DEFLATED, 15, 9, strategy)
    data = z.compress(raw) + z.flush()
    image = chunk(b"IHDR", struct.pack(">II5B", w, h, 8, 2, 0, 0, 0))
    image += chunk(b"tEXt", b"note\0sample")
    image += b"".join(chunk(b"IDAT", data[i:i + 65536])
                      for i in range(0, len(data), 65536))
    return b"\x89PNG\r\n\x1a\n" + image + chunk(b"IEND", b"")


def members(archive):
    info = json.loads(call(PACK, "info", archive))
    assert info["packed"] == archive.stat().st_size
    return {r["path"]: r for r in info["entries"]}


def check_archive(archive, out, reference, dirs):
    call(PACK, "verify", archive, meter=True)
    rows = members(archive)
    assert {p for p, e in rows.items() if e["kind"] == "dir"} == dirs
    assert {p: e["sha256"] for p, e in rows.items() if e["kind"] != "dir"} == reference
    call(PACK, "unpack", archive, out, meter=True)
    assert digest(out) == reference
    assert {p.relative_to(out).as_posix() for p in out.rglob("*") if p.is_dir()} == dirs
    assert (out / ".hidden").stat().st_mode & 0o777 == (0o666 if os.name == "nt" else 0o751)
    return rows


def run(work, legacy):
    help_text=call(PACK, "--codecs")
    assert all(x in help_text for x in (b"MGD1", b"SPD1", b"IMG1", b"JPG1", b"JGR1"))
    src = work / "源"
    inner = src / "子目录"
    (inner / "空目录").mkdir(parents=True)
    dirs = {"子目录", "子目录/空目录"}
    (inner / "空文件").touch()
    (src / ".hidden").write_bytes(b"keep me")
    (src / ".hidden").chmod(0o751)
    (src / "rle.png").write_bytes(png(0, 6, zlib.Z_RLE))
    (src / "level1.png").write_bytes(png(1, 1, zlib.Z_DEFAULT_STRATEGY))
    (src / "other.png").write_bytes(png(2, 6, zlib.Z_HUFFMAN_ONLY))
    (inner / "副本.png").write_bytes((src / "rle.png").read_bytes())
    ref = digest(src)
    (src / ".DS_Store").write_bytes(b"legacy root")
    (inner / ".DS_Store").write_bytes(b"legacy child")
    original = digest(src)
    matched = ("rle.png", "level1.png")

    # Distinguish newly supported recipes from the larger IMG1 fallback.
    for mode, flags in (("forced", ["--force-shc"]), ("smart", [])):
        archive = work / (mode + ".shpack")
        call(PACK, "pack", "--cpu", *flags, archive, src, meter=True)
        rows = check_archive(archive, work / mode, ref, dirs)
        for name in matched:
            row = rows[name]
            assert row["kind"].startswith("SHC-") and row["kind"] != "SHC-IMG1", row
            assert row["stored"] < row["size"], row
        other = rows["other.png"]
        if mode == "forced":
            assert other["kind"] == "SHC-IMG1" and other["stored"] > other["size"]
            assert other["codec"] == "FUS1" and other["alphaBytes"] == 0
            assert other["colorBytes"] + other["repairBytes"] + 36 == other["stored"]
        else:
            assert other["kind"] in ("store", "zstd")
            assert all(r["stored"] <= r["size"] for r in rows.values())

    old = work / "原包.shpack"
    if legacy:
        call(legacy, "pack", "--cpu", old, src)
        ref = original  # Finder metadata already in old archives must survive.
        rows = members(old)
        for name in matched:
            row = rows[name]
            assert row["kind"] == "SHC-IMG1" and row["stored"] > row["size"], row
            assert row["codec"] == "FUS1" and row["repairBytes"] > 0
    else:
        call(PACK, "pack", "--fast", old, src)
    check_archive(old, work / "old", ref, dirs)
    old_bytes = old.read_bytes()
    assert original == digest(src)
    src.rename(work / "已移走")  # No dependency on the original directory.
    new = work / "优化.shpack"
    call(PACK, "optimize", old, new, "--cpu", meter=True)
    assert new.stat().st_size < len(old_bytes)
    check_archive(new, work / "new", ref, dirs)

    # Existing destinations and bad data must fail without partial publication.
    new_bytes = new.read_bytes()
    call(PACK, "optimize", old, old, success=False)
    call(PACK, "optimize", old, new, success=False)
    damaged = work / "损坏.shpack"
    damaged.write_bytes(old_bytes[:10] + bytes([old_bytes[10] ^ 1]) + old_bytes[11:])
    target = work / "未完成.shpack"
    call(PACK, "optimize", damaged, target, success=False)
    call(PACK, "optimize", old, target, "--force-shc", success=False)
    assert not target.exists() and not list(work.glob(".shpack.*"))

    again = work / "再次优化.shpack"
    call(PACK, "optimize", new, again, meter=True)
    assert again.stat().st_size <= len(new_bytes)
    check_archive(again, work / "again", ref, dirs)
    maximum = work / "极致优化.shpack"
    call(PACK, "optimize", "--max", "--budget", "1", again, maximum, meter=True)
    assert maximum.stat().st_size <= again.stat().st_size
    check_archive(maximum, work / "maximum", ref, dirs)
    fast = work / "快速优化.shpack"
    call(PACK, "optimize", maximum, fast, "--fast", "--jobs", "1", meter=True)
    assert fast.stat().st_size <= maximum.stat().st_size
    check_archive(fast, work / "fast", ref, dirs)
    assert old.read_bytes() == old_bytes and new.read_bytes() == new_bytes

    # A tiny stored file has no opportunities for further compression.
    tiny = work / "tiny.txt"
    tiny.write_bytes(b"x")
    packed, copied = work / "tiny.shpack", work / "same.shpack"
    call(PACK, "pack", packed, tiny)
    call(PACK, "optimize", packed, copied, meter=True)
    assert packed.read_bytes() == copied.read_bytes()
    call(PACK, "verify", copied, meter=True)
    print("PASS", "legacy 1.1" if legacy else "fast archive", len(old_bytes),
          "->", len(new_bytes), "->", again.stat().st_size,
          "->", maximum.stat().st_size,
          "bytes, PNG profiles, fallback, paths, SHA-256, errors and progress")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--legacy", type=Path, help="optional shpack 1.1 CLI")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="shpack-optimize-") as temp:
        run(Path(temp), args.legacy.resolve() if args.legacy else None)
