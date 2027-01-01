"""Run synthetic GSC1/GSA1 interchange checks and optionally read the two hardware ZIPs."""
import argparse
from base64 import b64decode
from functools import partial
from hashlib import sha256
import json
import os
from pathlib import Path
from struct import pack, unpack_from
import subprocess
import tempfile
from zipfile import ZipFile
from zlib import compress

from backend import DEVICE, PACK
from image_reference import decode_image, png_chunk, read_png

PRESETS = (("default", ()), ("fast", ("--fast",)))
HARDWARE = {
    "89ffedaf333c544ec24fd5599a8100868d3a67ab5b75b4e61a9befa264c0f3ac": "Apple M4",
    "e111455996e6dadb1c110be7136d24268a24fe16217cd6cdf80778cf679e26cf": "RTX 5060",
}


def run(cli, *args, reject=False, device=DEVICE):
    result = subprocess.run([cli, *args], env={**os.environ, "MICA_GPU": device},
                            capture_output=True, timeout=120)
    if result.returncode != int(reject):
        raise AssertionError((args, result.returncode, result.stderr.decode(errors="replace")))
    return result.stdout


def raster(w, h, channels=4, colours=0, ramp=False):
    data = bytearray()
    for y in range(h):
        for x in range(w):
            if ramp:
                g = (x * 5 + y * 7 + (x * y >> 8)) & 255
                pixel = ((g + (x * y >> 6)) & 255, g, (g + ((x*x + y*y) >> 7)) & 255,
                         0 if (x + y) % 13 == 0 else 255)
            else:
                i = (x + y * 3) % (colours or 256)
                blue = i * 3 + 7 if colours else x * x + y
                pixel = (i, (i * 5 + 11) & 255, blue & 255, 0 if i % 3 == 0 else 255)
            data.extend(pixel[:channels])
    return w, h, channels, bytes(data)


def original_png(image, level=6):
    w, h, c, data = image
    header = pack(">II5B", w, h, 8, 2 if c == 3 else 6, 0, 0, 0)
    rows = b"".join(b"\0" + data[i:i + w*c] for i in range(0, len(data), w*c))
    body = compress(rows, level)
    # Split both the zlib header and the Adler-32 trailer across chunks.
    parts = (body[:1], b"", body[1:-2], body[-2:])
    return (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", header) + png_chunk(b"tEXt", b"Mica\0Cross-check")
            + b"".join(png_chunk(b"IDAT", x) for x in parts) + png_chunk(b"IEND", b""))


def metadata_chunks(data):
    result = [[], []]
    pos, post = 8, False
    while pos < len(data):
        n, kind = unpack_from(">I4s", data, pos)
        end = pos + 12 + n
        assert end <= len(data)
        if kind == b"IDAT":
            post = True
        elif kind not in (b"IHDR", b"IEND"):
            result[int(post)].append(data[pos:end])
        pos = end
    return result


# A synthetic LCMS-created sRGB ICC profile with a fixed creation date.
# Already zlib-compressed for iCCP; no Pillow or ICC decoder dependency.
ICC_ZLIB = b64decode(
    "eJx1kb1Lw1AUxU9bpaKVDjqIOGSo4tCCKIij1qFLkVIrWHVJXpNGSNLwkiDFVXBxKDiILn4N/ge6Cq4KgqAIIs6Ofi1S4n1NoUXa+3i5P07uudzcAOGswUynZx4wLZfnM2lptbgmRd8RotMImTn2Qi6XRdf4eQxqH1KiV/e6jjFQUh0GhPqIZ5nNXWKaBtkt1xa8RzzMdLlEfEKc5DQg8a3QlYDfBJcD/hLMC/lFICx6SuU2VtqY6dwkniROmIbHmvOIL4mp1soy5VG6Y3CQRwZpSFDgYRMGXKQoW7Szzr6phm8JFfIwetqogpOjDJ28SVI96qpS1khX6Rioir3/36ejzUwH3WNpoPfV9z/Hgeg+UK/5/u+p79fPgMgLcG21/BXa09w36bWWljgG4jvA5U1LUw6Aq11g5NmWudyQInTDmgZ8XACDRWDoHuhfD3bVfI/zJ6CwTb/oDjg8AiaoPr7xBz4rZ7A="
)


def exif():
    # TIFF IFD0 orientation=6 plus a complete latitude/longitude GPS IFD,
    # with deliberately synthetic (not personal) coordinates.
    def ascii_entry(tag, val):
        return pack("<HHI4s", tag, 2, 2, val + b"\0\0\0")

    return (pack("<2sHIH", b"II", 42, 8, 2)
            + pack("<HHI4s", 0x112, 3, 1, pack("<H", 6) + b"\0\0")
            + pack("<HHIII", 0x8825, 4, 1, 38, 0)
            + pack("<H", 4)
            + ascii_entry(1, b"N") + pack("<HHII", 2, 5, 3, 92)
            + ascii_entry(3, b"E") + pack("<HHIII", 4, 5, 3, 116, 0)
            + pack("<12I", 22, 1, 0, 1, 0, 1, 114, 1, 0, 1, 0, 1))


def with_metadata(image):
    raw = original_png(image)
    color = (png_chunk(b"iCCP", b"Mica Synthetic sRGB\0\0" + ICC_ZLIB) if image[2] == 4
             else png_chunk(b"gAMA", pack(">I", 45455)) + png_chunk(b"sRGB", b"\0"))
    before = (color
              + png_chunk(b"pHYs", pack(">IIB", 2835, 2835, 1))
              + png_chunk(b"eXIf", exif())
              + png_chunk(b"iTXt", b"XML:com.adobe.xmp\0\0\0\0\0<x/>")
              + png_chunk(b"vpAg", bytes(range(19))))
    after = (png_chunk(b"tEXt", b"Comment\0Retained after IDAT")
             + png_chunk(b"zTXt", b"Remark\0\0" + compress(b"compressed annotation"))
             + png_chunk(b"tIME", pack(">H5B", 2026, 1, 1, 12, 3, 4)))
    return raw[:33] + before + raw[33:-12] + after + raw[-12:]


def digest(data):
    return sha256(data).hexdigest() if data is not None else None


def check(shc, shpack, work, bundle=None, backend=DEVICE, reader=None):
    # A separate reader also exercises pure CPU builds without any GPU code.
    read_shc, read_shpack, read_backend = reader or (shc, shpack, backend)
    write = partial(run, device=backend)
    read = partial(run, device=read_backend)
    selection = ("--backend", "cpu") if backend == "cpu" else (PACK,)
    images = {"tiled": raster(35, 17, 3), "palette": raster(11, 17, 4, 7),
              "indexed": raster(513, 33, 4, 23), "adaptive": raster(129, 128),
              "rgba": raster(517, 199, ramp=True)}
    files = {
        "empty-dir": None, "nested": None, "nested/原件": None, "zero-length.bin": b"",
        "nested/ordinary.bin": bytes(range(235)) * 532 + b"Mica\x1a\n\x01",
        "note.txt": "Mica · GSA1\nA byte-exact original.\n".encode(),
        "nested/原件/透明.png": original_png(raster(53, 33, 4, 23), 0),
        "nested/rgb-stored.png": original_png(raster(78, 65, 3), 0),
        "nested/rgb-dynamic.png": original_png(raster(65, 127, 3)),
        "nested/原件/color-ramp.png": original_png(images["rgba"]),
        "nested/medium.png": original_png(raster(219, 176, ramp=True)),
    }
    modes = set()
    for name, image in images.items():
        src = work / (name + ".png")
        src.write_bytes(original_png(image) if bundle else with_metadata(image))
        for preset, flags in PRESETS:
            frame = work / f"{name}-{preset}.gsc"
            if bundle:
                frame.write_bytes(bundle.read("gsc/" + frame.name))
            else:
                write(shc, "pack", "gsc1", "--pixels", *flags, src, frame)
            data = frame.read_bytes()
            mode = unpack_from("<I", data, 4)[0]
            modes.add(mode)
            if mode >= 3:
                assert decode_image(data) == image
            read(read_shc, "verify", frame)
            out = frame.with_suffix(".png")
            read(read_shc, "unpack", frame, out)
            exported = out.read_bytes()
            assert read_png(exported, *image[:3]) == image[3]
            if name in ("palette", "indexed", "adaptive") and not bundle:
                # These synthetic rasters are intentionally compressible.
                # Include a margin for preserved metadata, but fail the
                # former full stored-buffer exporter.
                metadata_size = sum(len(chunk) for region in metadata_chunks(exported) for chunk in region)
                assert len(exported) < len(image[3]) + image[1] + metadata_size
            # The old pinned hardware exchange predates GSM1. New files must
            # contain exactly the source metadata, including order and CRC.
            if not bundle:
                assert metadata_chunks(out.read_bytes()) == metadata_chunks(src.read_bytes())
                bad = work / "bad-metadata.gsc"
                bad.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
                read(read_shc, "verify", bad, reject=True)
                read(read_shc, "unpack", bad, work / "bad-output.png", reject=True)
                assert not (work / "bad-output.png").exists()
    assert modes == {1, 2, 3, 4, 5}
    unavailable = "cuda" if DEVICE == "metal" else "metal"
    blocked = work / "blocked.gsc"
    run(shc, "pack", "gsc1", "--pixels", work / "adaptive.png", blocked, device=unavailable, reject=True)
    run(shc, "unpack", work / "adaptive-default.gsc", blocked, device=unavailable, reject=True)
    assert not blocked.exists()

    src = work / "originals"
    src.mkdir()
    for name, data in files.items():
        if data is None:
            (src / name).mkdir()
        else:
            # The local zlib version can emit a different valid PNG.
            # Compare to the exact archived input from the pinned exchange.
            if bundle:
                files[name] = bundle.read("originals/" + name)
            (src / name).write_bytes(files[name])
    for preset, flags in PRESETS:
        archive = work / (preset + ".gsa")
        if bundle:
            archive.write_bytes(bundle.read("gsa/" + archive.name))
        else:
            write(shpack, "pack", *selection, *flags, archive, src)
        info = json.loads(run(shpack, "info", archive, device="cpu"))
        assert info["format"] == "GSA1"
        assert {e["path"]: e["sha256"] for e in info["entries"] if e["kind"] != "dir"} == {
            name: digest(data) for name, data in files.items() if data is not None}
        read(read_shpack, "verify", archive)
        out = work / preset
        read(read_shpack, "unpack", archive, out)
        assert {p.relative_to(out).as_posix(): p.read_bytes() if p.is_file() else None
                for p in out.rglob("*")} == files
        member = "nested/原件/透明.png"
        selected = work / (preset + "-selected")
        read(read_shpack, "unpack", archive, selected, member)
        assert (selected / member).read_bytes() == files[member]
        assert sum(p.is_file() for p in selected.rglob("*")) == 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shc", type=Path)
    parser.add_argument("shpack", type=Path)
    parser.add_argument("exchange", type=Path, nargs="*", help="hardware ZIPs listed in INTEROP.md")
    parser.add_argument("--cpu", action="store_true", help="use native CPU encoding and decoding")
    args = parser.parse_args()
    target = "cpu" if args.cpu else DEVICE
    for path in args.exchange or [None]:
        with tempfile.TemporaryDirectory(prefix="mica-gsc-interop-") as temp:
            if path:
                device = HARDWARE[digest(path.read_bytes())]
                with ZipFile(path) as z:
                    check(args.shc.resolve(), args.shpack.resolve(), Path(temp), z, backend=target)
            else:
                device = target
                check(args.shc.resolve(), args.shpack.resolve(), Path(temp), backend=target)
            print(f"PASS {device} to {target}, 10 GSC1 images, 2 GSA1 archives and single-file extraction")
