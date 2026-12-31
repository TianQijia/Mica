"""Standalone SRC1 GSC originals, both presets, including real recipe replay."""
import argparse
from hashlib import sha256
from pathlib import Path
from struct import pack, pack_into, unpack_from
import tempfile

from test_interop import PRESETS, original_png, raster, run, with_metadata
from image_reference import png_chunk


def check(cli, work):
    fixtures = (
        original_png(raster(517, 199, 4, 7), level=0),
        with_metadata(raster(129, 128, ramp=True)),
        original_png(raster(11, 17, 3), level=6),
    )
    methods = set()
    for i, src_bytes in enumerate(fixtures):
        src = work / f"source-{i}.png"
        src.write_bytes(src_bytes)
        for name, flags in PRESETS:
            packed = work / f"source-{i}-{name}.gsc"
            restored = work / f"source-{i}-{name}.png"
            run(cli, "pack", "gsc1", *flags, src, packed)
            stream = packed.read_bytes()
            assert stream[:8] == b"GSC1SRC1"
            method, size, length = unpack_from("<III", stream, 8)
            assert size == len(src_bytes) and length == len(stream)-68
            assert stream[36:68] == sha256(src_bytes).digest()
            methods.add(method)
            run(cli, "info", packed)
            run(cli, "verify", packed)
            run(cli, "unpack", packed, restored)
            assert restored.read_bytes() == src_bytes
            broken = work / "broken.gsc"
            broken.write_bytes(stream[:-1] + bytes((stream[-1] ^ 1,)))
            run(cli, "verify", broken, reject=True)
            invalid = work / "invalid.png"
            run(cli, "unpack", broken, invalid, reject=True)
            assert not invalid.exists()
    assert 1 in methods, f"No actual PNG replay was exercised: {methods}"
    # Source mode is byte-exact archival, not a claim an already-damaged
    # original renders. A PNG with valid chunk CRCs but invalid DEFLATE data
    # must survive the raw fallback; pixel mode must reject it.
    damaged = (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR",pack(">II5B",16,16,8,2,0,0,0))
               + png_chunk(b"IDAT",b"\x78\x01\xff\xff\xff\xff\0\0") + png_chunk(b"IEND",b""))
    src = work / "damaged-original.png"
    src.write_bytes(damaged)
    frame = work / "damaged-original.gsc"
    restored = work / "damaged-restored.png"
    run(cli,"pack","gsc1","--fast",src,frame)
    assert unpack_from("<I",frame.read_bytes(),8)[0] == 0
    run(cli,"verify",frame)
    run(cli,"unpack",frame,restored)
    assert restored.read_bytes() == damaged
    pixels = work / "damaged-pixels.gsc"
    run(cli,"pack","gsc1","--pixels",src,pixels,reject=True)
    assert not pixels.exists()
    print("GSC source originals: both presets, SHA-256 exact, actual GPB1 replay, corruption rejected")


def make_bmp(width, height, bpp):
    channels = bpp // 8
    pitch = (width * channels + 3) & ~3
    offset = 67
    body = bytearray(offset + pitch * abs(height) + 9)
    body[0:2] = b"BM"
    pack_into("<IHHI", body, 2, len(body)-9, 0x1234, 0xabcd, offset)
    pack_into("<IiiHHIIiiII", body, 14, 40, width, height, 1, bpp, 0,
              pitch * abs(height), 2835, 2835, 0, 0)
    body[54:offset] = b"header-extra!"
    for y in range(abs(height)):
        pixel = bytes((y % 4, 91, 47, y % 5))[:channels]
        start = offset + pitch*y
        body[start:start+width*channels] = pixel * width
        body[start+width*channels:start+pitch] = bytes((17, 43, 91))[:pitch-width*channels]
    body[-9:] = b"trailing!"
    return bytes(body)


def check_bmp(cli, work):
    fixtures = [make_bmp(513, 129, 24), make_bmp(517, -137, 32),
                make_bmp(1, -1, 24)]
    methods = set()
    for i, src_bytes in enumerate(fixtures):
        src = work / f"bmp-{i}.bmp"
        src.write_bytes(src_bytes)
        for name, flags in PRESETS:
            packed = work / f"bmp-{i}-{name}.gsc"
            restored = work / f"bmp-{i}-{name}.bmp"
            run(cli, "pack", "gsc1", *flags, src, packed)
            stream = packed.read_bytes()
            assert stream[:8] == b"GSC1BMP1"
            method, size, length = unpack_from("<III", stream, 8)
            assert size == len(src_bytes) and length == len(stream)-68
            assert method in (0, 3) and stream[36:68] == sha256(src_bytes).digest()
            methods.add(method)
            run(cli, "verify", packed)
            run(cli, "unpack", packed, restored)
            assert restored.read_bytes() == src_bytes
            broken = work / "broken.bmp.gsc"
            broken.write_bytes(stream[:-1] + bytes((stream[-1] ^ 1,)))
            run(cli, "verify", broken, reject=True)
    assert 3 in methods and 0 in methods, f"Expected specialized and stored BMP methods: {methods}"
    source_dir, target_dir, restored_dir = (work / name for name in ("mixed", "frames", "restored"))
    source_dir.mkdir()
    (source_dir / "one.bmp").write_bytes(fixtures[0])
    (source_dir / "two.png").write_bytes(original_png(raster(45, 25, 4), level=0))
    run(cli, "pack", "gsc1", "--batch", source_dir, target_dir)
    run(cli, "unpack", "--batch", target_dir, restored_dir)
    assert sorted(p.name for p in restored_dir.iterdir()) == ["one.bmp", "two.png"]
    for p in source_dir.iterdir():
        assert (restored_dir / p.name).read_bytes() == p.read_bytes()
    malformed = bytearray(fixtures[0])
    pack_into("<I", malformed, 30, 3)  # BI_BITFIELDS is unsupported
    src = work / "bad.bmp"
    src.write_bytes(malformed)
    run(cli, "pack", "gsc1", src, work / "bad.gsc", reject=True)
    print("GSC BMP source: SHA-256 exact, native raster and stored fallback, mixed batches")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shc", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="mica-gsc-src-") as path:
        check(args.shc.resolve(), Path(path))
        check_bmp(args.shc.resolve(), Path(path))
