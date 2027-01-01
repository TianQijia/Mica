#!/usr/bin/env python3
"""Deterministic mixed viewer fixtures, optionally encoded by a previous build.

Use a fresh ROOT per run. No image library or GPU is required for generation.
"""
import argparse
from pathlib import Path
from struct import unpack_from

from test_backends import BACKENDS, Native, put
from test_common_sources import FIXTURES
from test_interop import original_png, raster
from test_source_exact import make_bmp
from test_tiff_native import classic


def create(root: Path) -> Path:
    source = root / "input"
    source.mkdir(parents=True)
    # RGB8 pixel (x, y) = (i, 5*i + 11, 3*i + 7), i = (x + 3*y) % colours.
    # Uncompressed IDAT lets both small files use the same GPB1 replay batch.
    for name, w, h, colours in (("a", 257, 129, 7), ("b", 259, 131, 13)):
        put(source, f"images/{name}.png", original_png(raster(w, h, 3, colours), level=0))
    put(source, "images/rgb.bmp", make_bmp(513, 129, 24))
    put(source, "images/rgb.tiff", classic("<", 3)[0])
    put(source, "images/photo.jpg", FIXTURES["same.JPEG"])
    put(source, "docs/a.txt", b"First member\n" * 4096)
    put(source, "docs/b.txt", b"Second member\n" * 2048)
    put(source, "docs/empty.bin", b"")
    put(source, "docs/empty", None)
    put(source, "other.txt", b"Independent path\n")
    return source


def encode(root: Path, native: Native):
    source = root / "input"
    archive = root / "legacy.gsa"
    native.pack_archive(source, archive, ("--cpu-jpeg",))
    data = archive.read_bytes()
    # Require two real records in one batch. A stored PNG would exercise
    # original retrieval but would miss the shared raster decoding path.
    offset = data.index(b"GPB1")
    count, a, b = unpack_from("<III", data, offset + 4)
    if count != 2 or not a or not b:
        raise AssertionError("Expected a shared two-image GPB1 batch")
    for path in sorted((source / "images").iterdir()):
        native.pack_image(path, root / (path.name + ".gsc"), ())
    native.pack_image(source / "images/a.png", root / "pixels.gsc", (), pixels=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--bin", type=Path, help="also generate test archives with shc/shpack")
    parser.add_argument("--backend", choices=BACKENDS, default="cpu")
    args = parser.parse_args()
    create(args.root)
    if args.bin:
        encode(args.root, Native(args.bin, args.backend))
