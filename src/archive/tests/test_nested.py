"""Test three real SHPACK layers. No external artwork or Python packages."""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess as sp
import tempfile
import zlib

BIN = Path(__file__).resolve().parents[3] / "build" / "bin"
SHC = Path(os.environ.get("SHC_CLI", BIN / "shc")).resolve()
PACK = Path(os.environ.get("SHPACK_CLI", BIN / "shpack")).resolve()


def call(*args):
    return sp.check_output(args)


def check(path, expected):
    assert path.stat().st_size == expected.stat().st_size
    assert hashlib.sha256(path.read_bytes()).digest() == hashlib.sha256(expected.read_bytes()).digest()


def chunk(tag, buf):
    return struct.pack(">I", len(buf)) + tag + buf + struct.pack(">I", zlib.crc32(tag + buf))


def test(work):
    png = work / "drawing.png"
    w, h = 512, 256
    raw = b"".join(b"\0" + bytes(v & 255 for x in range(w) for v in (x, y, x + y)) for y in range(h))
    png.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB",w,h,8,2,0,0,0))
                    + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
    image = work / "drawing.shc"
    call(SHC, "pack", "fusion", png, image)
    note = work / "notes.txt"
    note.write_text("First edition\n" * 12)
    inner, middle, outer = (work / (name + ".shpack") for name in ("inner", "middle", "outer"))
    call(PACK, "pack", inner, image, note)
    call(PACK, "pack", middle, inner, image)
    call(PACK, "pack", outer, middle, inner)
    optimized = work / "optimized.shpack"
    call(PACK, "optimize", outer, optimized, "--max", "--budget", "1")
    assert optimized.stat().st_size <= outer.stat().st_size
    for archive in (inner, middle, outer, optimized):
        call(PACK, "verify", archive)
    for index, (package, files) in enumerate([
        (optimized, [middle, inner]),
        (work / "0" / middle.name, [inner, image]),
        (work / "1" / inner.name, [image, note]),
    ]):
        out = work / str(index)
        info = json.loads(call(PACK, "info", package))
        assert {e["path"] for e in info["entries"]} == {f.name for f in files}
        call(PACK, "unpack", package, out)
        assert set(out.iterdir()) == {out / f.name for f in files}
        for expected in files:
            check(out / expected.name, expected)
    call(SHC, "verify", work / "2" / image.name)
    call(PACK, "unpack", optimized, work / "selected", middle.name)
    check(work / "selected" / middle.name, middle)
    assert len(list((work / "selected").iterdir())) == 1
    print("PASS: three SHPACK levels, nested SHC, optimization, selective extraction and SHA-256")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="mica-nested-") as d:
        test(Path(d))
