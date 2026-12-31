"""End-to-end 16K UHD image tests, including fallback under memory pressure.

Run separately from the small fixtures. The high-resolution case performs
real compression, decoding and pixel comparison, and requires a host with
sufficient RAM and Pillow. SHC_CLI / SHPACK_CLI override the two binaries.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[2]
SHC = Path(os.environ.get("SHC_CLI", ROOT / "src/frontends/macos/cli/shc")).resolve()
PACK = Path(os.environ.get("SHPACK_CLI", ROOT / "build/macos/archive/shpack")).resolve()
SIZE = 15360, 8640
SQUARE = 16384, 16384


def chunk(stream, tag, payload):
    stream.write(struct.pack(">I", len(payload)))
    stream.write(tag)
    stream.write(payload)
    stream.write(struct.pack(">I", zlib.crc32(payload, zlib.crc32(tag))))


def pixels(w, h):
    """16 × 8 colour runs spanning the whole frame, including hidden RGB."""
    for y in range((h + 7) // 8):
        row = bytearray()
        for x in range((w + 15) // 16):
            rgba = bytes((x % 256, y % 256, (x + y) % 256, 255))
            row.extend(rgba * 16)
        del row[4 * w:]
        row[:4] = bytes((239, 127, y % 256, 0))
        row[-4:] = bytes((0, 183, 29, 128))
        for _ in range(min(8, h - y * 8)):
            yield row


def fixture(path, size=SIZE):
    """Write the input incrementally. The comparison uses the source rows."""
    z = zlib.compressobj(1, zlib.DEFLATED, 15, 9)
    payload = bytearray()
    with path.open("xb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        chunk(f, b"IHDR", struct.pack(">II5B", *size, 8, 6, 0, 0, 0))
        chunk(f, b"tEXt", b"Description\0SHC large RGBA test")
        for row in pixels(*size):
            payload.extend(z.compress(b"\0" + row))
            if len(payload) >= 65536:
                chunk(f, b"IDAT", payload[:65536])
                del payload[:65536]
        payload.extend(z.flush())
        while payload:
            chunk(f, b"IDAT", payload[:65536])
            del payload[:65536]
        chunk(f, b"IEND", b"")


def call(*args, low_memory=False, failure=False):
    env = os.environ.copy()
    if low_memory:
        env["SHC_MEMORY_BUDGET_MIB"] = "512"
    result = subprocess.run(args, env=env, capture_output=True, text=True)
    assert (result.returncode > 0 if failure else result.returncode == 0), (
        args, result.returncode, result.stdout[-800:], result.stderr[-800:]
    )
    return result.stdout + result.stderr if failure else result.stdout


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as f:
        for part in iter(lambda: f.read(1 << 20), b""):
            digest.update(part)
    return digest.hexdigest()


def check_rgba(path, size, expected=None):
    from PIL import Image

    # Raise Pillow's warning threshold only to the test's known dimensions.
    # Compare row strips to avoid a full second image-sized byte buffer.
    w, h = size
    previous = Image.MAX_IMAGE_PIXELS
    try:
        Image.MAX_IMAGE_PIXELS = w * h
        with Image.open(path) as image:
            assert (image.size, image.mode, image.format) == (size, "RGBA", "PNG")
            if expected is None:
                expected = pixels(w, h)
            for top in range(0, h, 32):
                end = min(top + 32, h)
                strip = image.crop((0, top, w, end)).tobytes()
                assert strip == b"".join(next(expected) for _ in range(top, end)), top
    finally:
        Image.MAX_IMAGE_PIXELS = previous


def check_png_retry(directory):
    # A repeated random row is larger than the DEFLATE history window.
    # Without PNG filters the stream exceeds 512 MiB. The Up filter turns
    # every row after the first into zeros, making the retry inexpensive.
    w, h = 16384, 8300
    row = random.Random(78).randbytes(4*w)
    png, archive, out = (directory / name for name in ("up.png", "up.shc", "retry.png"))
    compressor = zlib.compressobj(4)
    payload = bytearray(compressor.compress(b"\0"+row))
    repeat = b"\2"+bytes(4*w)
    for _ in range(h-1):
        payload.extend(compressor.compress(repeat))
    payload.extend(compressor.flush())
    with png.open("xb") as stream:
        stream.write(b"\x89PNG\r\n\x1a\n")
        chunk(stream, b"IHDR", struct.pack(">II5B", w, h, 8, 6, 0, 0, 0))
        chunk(stream, b"IDAT", payload)
        chunk(stream, b"IEND", b"")
    call(SHC, "pack", png, archive)
    call(SHC, "unpack", archive, out)
    check_rgba(out, (w, h), iter([row]*h))
    print("PASS PNG size limit and standard compression retry", out.stat().st_size, flush=True)


def archive_entry(archive, png, digest, size, *, fallback=False):
    # Listing an existing large image must not allocate its pixels.
    meta = json.loads(call(PACK, "info", archive, low_memory=True))
    entry, = meta["entries"]
    assert entry["path"] == png.name and entry["sha256"] == digest
    assert entry["size"] == png.stat().st_size and entry["stored"] <= entry["size"]
    if fallback:
        assert entry["kind"] in {"store", "zstd"}, entry
    else:
        assert entry["kind"] == "SHC-RGBA", entry
        assert (entry["width"], entry["height"]) == size
    destination = archive.with_suffix(".extracted")
    if not fallback:
        msg = call(PACK, "unpack", archive, destination, low_memory=True, failure=True)
        assert "内存" in msg and not destination.exists(), msg
        assert not list(archive.parent.glob(".shpack.*"))
    call(PACK, "unpack", archive, destination, low_memory=fallback)
    assert list(destination.iterdir()) == [destination / png.name]
    assert sha256(destination / png.name) == digest
    return entry


def run_case(directory, size):
    w, h = size
    directory.mkdir()
    png = directory / "大图.png"
    fixture(png, size)
    digest = sha256(png)
    shc = directory / "single.shc"
    back = directory / "restored.png"
    archive = directory / "pictures.shpack"
    print(f"Testing {w} × {h} RGBA, {png.stat().st_size} bytes, SHA-256 {digest}", flush=True)

    failure = call(SHC, "pack", png, shc, low_memory=True, failure=True)
    assert "内存" in failure and not shc.exists(), failure
    ordinary = directory / "ordinary.shpack"
    message = call(PACK, "pack", ordinary, png, low_memory=True)
    assert "内存" in message, message
    archive_entry(ordinary, png, digest, size, fallback=True)
    print("PASS 512 MiB limit, single-image refusal and exact archive fallback", flush=True)

    call(SHC, "pack", *(['metalfit'] if size==SQUARE else []), png, shc)
    with shc.open("rb") as stream:
        assert stream.read(4) == b"SRA1"
    meta = call(SHC, "info", shc, low_memory=True)
    assert "SRA1" in meta and "RGBA" in meta and f"{w} × {h}" in meta
    msg = call(SHC, "unpack", shc, back, low_memory=True, failure=True)
    assert "内存" in msg and not back.exists(), msg
    call(SHC, "unpack", shc, back)
    check_rgba(back, size)
    print(f"PASS {w*h:,} RGBA pixels including hidden RGB", flush=True)

    flags=["--max", "--budget", "1"] if size==SQUARE else ["--cpu"]
    call(PACK, "pack", *flags, archive, png)
    entry = archive_entry(archive, png, digest, size)
    assert sha256(png) == digest
    print(f"PASS {entry['kind']}, {entry['codec']}, {archive.stat().st_size} bytes, exact PNG", flush=True)

    # Old archives can have a byte-only record due to a previous memory cap.
    # Test this route on the wallpaper-sized fixture without re-running an
    # additional high-memory 16K trial.
    if size == (4960, 6600):
        upgraded = directory / "optimized.shpack"
        before = sha256(ordinary)
        call(PACK, "optimize", ordinary, upgraded, "--cpu")
        assert sha256(ordinary) == before
        assert upgraded.stat().st_size < ordinary.stat().st_size
        archive_entry(upgraded, png, digest, size)
        print("PASS optimization after raising the memory budget", flush=True)


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--square",action="store_true",help="Also test the 16384 × 16384 limit using a supported GPU")
    options=parser.parse_args()
    assert call(PACK, "--formats").split() == call(SHC, "--formats").split()
    for mib in (512, 1024, 2048):
        env={**os.environ,"SHC_MEMORY_BUDGET_MIB":str(mib)}
        limits=[subprocess.check_output([exe,"--limits"],env=env,text=True) for exe in (PACK,SHC)]
        assert limits[0]==limits[1] and str((mib-128)*32768) in limits[0],limits
    with tempfile.TemporaryDirectory(prefix="shc-large-test-") as folder:
        run_case(Path(folder) / "wallpaper", (4960, 6600))
        run_case(Path(folder) / "16k", SIZE)
        if options.square:
            run_case(Path(folder) / "square", SQUARE)
            check_png_retry(Path(folder))
