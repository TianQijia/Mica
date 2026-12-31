"""Standalone SRC1 GSC originals, both presets, including real recipe replay."""
import argparse
from hashlib import sha256
from pathlib import Path
from struct import pack, unpack_from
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


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shc", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="mica-gsc-src-") as path:
        check(args.shc.resolve(), Path(path))
