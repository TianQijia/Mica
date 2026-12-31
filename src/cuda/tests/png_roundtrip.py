"""Run both PNG directions through the embedded CUDA modules in one process."""
import argparse
from hashlib import sha256
import io
from pathlib import Path
import random
import struct
import subprocess
import sys
import tarfile
from zlib import crc32

from PIL import Image

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts"))
from benchmark_qoi import select


def split_idat(data):
    out = bytearray(data[:8])
    pos = 8
    while pos < len(data):
        size, kind = struct.unpack_from(">I4s", data, pos)
        block = data[pos:pos+size+12]
        pos += len(block)
        if kind != b"IDAT":
            out += block
            continue
        for part in (b"", block[8:9], block[9:11], block[11:-4], b""):
            out += struct.pack(">I", len(part)) + kind + part + struct.pack(">I", crc32(kind+part))
    return bytes(out)


def check_image(worker, data, name):
    worker.stdin.write(struct.pack("<II", 3, len(data)))
    worker.stdin.write(data)
    worker.stdin.flush()
    rc, size = struct.unpack("<II", worker.stdout.read(8))
    if rc or not size:
        raise ValueError(f"PNG round trip failed for {name}")
    result = worker.stdout.read(size)
    with Image.open(io.BytesIO(result)) as f:
        f.verify()
    with Image.open(io.BytesIO(data)) as a, Image.open(io.BytesIO(result)) as b:
        if a.size != b.size or a.convert("RGBA").tobytes() != b.convert("RGBA").tobytes():
            raise ValueError(f"Changed RGBA for {name}")


def fixtures():
    rand = random.Random(311)
    for size in ((1, 1), (31, 9), (513, 127)):
        for mode in ("1", "L", "LA", "RGB", "RGBA", "P"):
            w, h = size
            a = Image.new(mode, size)
            for y in range(h):
                for x in range(w):
                    color = tuple(rand.randrange(256) for _ in a.getbands())
                    if mode == "P":
                        color = ((x + 3 * y) % 4,)
                    if mode == "RGBA" and x % 4 == 0:
                        color = color[:3] + (0,)
                    a.putpixel((x, y), color if len(color) > 1 else color[0])
            if mode == "P":
                a.putpalette([77, 0, 42, 1, 222, 3, 20, 13, 212, 77, 0, 42])
                a.info["transparency"] = bytes((0, 127, 255, 170))
            if mode in ("L", "RGB"):
                a.info["transparency"] = a.getpixel((0, 0))
            for level in (0, 6):
                out = io.BytesIO()
                a.save(out, "PNG", compress_level=level)
                yield split_idat(out.getvalue()), (size, mode, level)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("worker", type=Path)
    ap.add_argument("--all", action="store_true", help="verify all 2843 eligible QOI PNGs")
    ap.add_argument("--tar", type=Path, default=ROOT / "build/benchmarks/qoi_benchmark_suite.tar")
    args = ap.parse_args()
    with subprocess.Popen([args.worker, "--vectors"], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as worker:
        for i, (data, name) in enumerate(fixtures(), 1):
            check_image(worker, data, name)
        print("PNG synthetic round trips:", i, flush=True)
        if args.all:
            manifest = sha256()
            with tarfile.open(args.tar, "r:") as tar:
                items = select(tar, None, True)
                for i, (_, name, member) in enumerate(items, 1):
                    with tar.extractfile(member) as f:
                        data = f.read()
                    manifest.update(f"{name}\t{len(data)}\t{sha256(data).hexdigest()}\n".encode())
                    check_image(worker, data, name)
                    if i % 200 == 0:
                        print(i, flush=True)
            print("Native PNG → GSC1 → PNG", len(items), "manifest", manifest.hexdigest())
            assert len(items) == 2843
            assert manifest.hexdigest() == "019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b"
        worker.stdin.close()
        if worker.wait():
            raise RuntimeError("CUDA worker failed")


if __name__ == "__main__":
    main()
