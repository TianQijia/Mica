#!/usr/bin/env python3
"""Prepare a reproducible 64-image exact-original BMP corpus from official QOI tar."""
import argparse
from hashlib import sha256
from pathlib import Path
from struct import pack
import tarfile
from PIL import Image
from benchmark_qoi import select


def build(tar_path, target):
    target.mkdir(parents=True, exist_ok=False)
    manifest = []
    with tarfile.open(tar_path, "r:*") as tar:
        selected = select(tar, None, True)
        if len(selected) != 2843:
            raise ValueError(f"Expected canonical official QOI set of 2843 PNGs, got {len(selected)}")
        for i in range(64):
            _, _, member = selected[i * (len(selected) - 1) // 63]
            c = 3 if i % 2 == 0 else 4
            with tar.extractfile(member) as f, Image.open(f) as image:
                converted = image.convert("RGB" if c == 3 else "RGBA")
                w, h = converted.size
                source = converted.tobytes("raw", "BGR" if c == 3 else "BGRA")
            pitch = (w * c + 3) & ~3
            top = i % 3 == 0
            pixels = bytearray()
            for row in range(h):
                logical = row if top else h - 1 - row
                at = logical * w * c
                pixels.extend(source[at:at+w*c])
                pixels.extend((i+row+j)&255 for j in range(pitch-w*c))
            tail = b"Mica-tail" + bytes([i])
            size = 62 + len(pixels) + len(tail)
            data = (pack("<2sIHHI", b"BM", size, 0, 0, 62)
                    + pack("<IiiHHIIiiII", 40, w, -h if top else h, 1,
                           c*8, 0, len(pixels), 2835, 2835, 0, 0)
                    + b"MicaBMP!" + pixels + tail)
            name = f"{i:03d}.bmp"
            (target/name).write_bytes(data)
            manifest.append(f"{name}\t{len(data)}\t{sha256(data).hexdigest()}\n")
    text = "".join(manifest).encode("ascii")
    # Keep the manifest outside the benchmark payload.
    target.with_name(target.name+".manifest.tsv").write_bytes(text)
    print(f"Corpus manifest SHA-256: {sha256(text).hexdigest()}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("qoi_tar", type=Path)
    parser.add_argument("new_output_dir", type=Path)
    args = parser.parse_args()
    build(args.qoi_tar, args.new_output_dir)
