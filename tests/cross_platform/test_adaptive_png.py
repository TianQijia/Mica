"""Exercise both adaptive depths using PNGs with a split zlib header."""
import argparse
import os
from pathlib import Path
from struct import pack, unpack_from
import subprocess
from tempfile import TemporaryDirectory
import zlib


def ramp(repeat):
    w, h = 1536, 1024

    def chunk(tag, data):
        return pack(">I", len(data)) + tag + data + pack(">I", zlib.crc32(tag + data))

    def row(y):
        span = b"".join(bytes(((3*x + 5*y) & 255, (7*x + 11*y + (y >> 3)) & 255,
                               (x + y + 3*(x >> 6)) & 255)) * repeat
                        for x in range((w + repeat - 1) // repeat))
        return b"\0" + span[:3*w]

    stream = zlib.compress(b"".join(row(y) for y in range(h)), 6)
    assert stream[1] >> 6 == 2
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", stream[:1]) + chunk(b"IDAT", stream[1:]) + chunk(b"IEND", b""))


def check_depth(archive, expected):
    data = archive.read_bytes()
    assert data[8:12] == b"GPB1" and unpack_from("<I", data, 12)[0] == 1
    length, shell, recipe = unpack_from("<III", data, 16)
    assert 0 < shell + recipe + 8 < length
    offset = 28 + shell
    assert data[offset:offset+4] == b"MPR1"
    model, = unpack_from("<I", data, offset+16)
    actual = (model & 15, model >> 4 & 255, model >> 24)
    assert actual == (6, expected, 6), (actual, expected)


def exercise(cli, backend, root):
    env = dict(os.environ, MICA_GPU=backend)

    def run(op, *args):
        subprocess.run([cli, op, "--backend", backend, "--jobs", "4", *args], env=env, check=True)

    for repeat, depth in ((4, 32), (7, 24)):
        src = root / f"ramp{repeat}.png"
        src.write_bytes(ramp(repeat))
        for fast in (False, True):
            case = src.stem + ("-fast" if fast else "-standard")
            archive, restored = root / (case + ".gsa"), root / case
            run("pack", *(["--fast"] if fast else []), archive, src)
            # Fast may skip raster encoding for low-density inputs.
            if not fast or archive.read_bytes()[8:12] == b"GPB1":
                check_depth(archive, 16 if fast else depth)
            run("verify", archive)
            run("unpack", archive, restored)
            assert (restored / src.name).read_bytes() == src.read_bytes()
            print("PASS", backend, case, archive.stat().st_size, "B")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mica", type=Path)
    parser.add_argument("--backend", choices=("cpu", "cuda", "metal"), required=True)
    options = parser.parse_args()
    with TemporaryDirectory(prefix="mica-adaptive-") as folder:
        exercise(options.mica.resolve(strict=True), options.backend, Path(folder))
