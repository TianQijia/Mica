"""Exercise wrapper payloads, checksums and SHC inspection under a RAM cap."""
import ctypes as c
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib
from PIL import Image
from test_parity import call

ROOT = Path(__file__).resolve().parents[3]
CLI = os.environ.get("SHC_CLI", ROOT / "build/bin/shc")
LIB = c.CDLL(str(os.environ.get("SHC_LIB", ROOT / "src/decoder/libshc.dylib")))
LIB.shc_info.argtypes = (c.c_void_p, c.c_size_t, c.POINTER(c.c_uint), c.POINTER(c.c_uint))
for fn in (LIB.shc_decode, LIB.shc_decode_rgba):
    fn.argtypes = (c.c_void_p, c.c_size_t, c.c_void_p, c.c_size_t, c.c_int)


def check(data, image):
    src = c.create_string_buffer(data, len(data))
    w, h = c.c_uint(), c.c_uint()
    assert LIB.shc_info(src, len(src), c.byref(w), c.byref(h)) == 0
    assert (w.value, h.value) == image.size
    for mode, decode, workers in (("RGB", LIB.shc_decode, 1), ("RGBA", LIB.shc_decode_rgba, 8)):
        pixels = image.convert(mode).tobytes()
        out = c.create_string_buffer(len(pixels))
        assert decode(src, len(src), out, len(out), workers) == 0
        assert out.raw == pixels and src.raw == data


def sealed(stream):
    return stream + struct.pack("<I", zlib.crc32(stream))


def payloads(folder):
    w, h = 337, 251
    rgb = Image.frombytes("RGB", (w, h), bytes(v & 255 for y in range(h) for x in range(w)
                                             for v in (x + 2*y, x ^ y, x*y)))
    ink = rgb.copy()
    ink.paste("white", (0, 0, 4*w//5, h))
    palette = rgb.quantize(colors=8).convert("RGB")
    for method, image in enumerate((rgb.crop((0, 0, 27, 19)), ink, palette, rgb)):
        png = folder / f"{method}.png"
        image.save(png)
        def encode(mode):
            path = folder / f"{method}-{mode}.shc"
            call(CLI, "pack", mode, png, path)
            data = path.read_bytes()
            assert data[16] == method
            check(data, image)
            return data

        encode("fusion")
        data = encode("fitted")
        if method < 3:
            # These codecs store the same TUR1 payload for fallback methods.
            for tag in (b"TUR1", b"DIC1", b"MGD1", b"VIV1", b"HUE1", b"SPD1"):
                check(sealed(tag + data[4:-4]), image)

        # Force all PRO1 transforms independently of the encoder's winner.
        # Each transform is its own inverse. A transpose swaps the dimensions.
        r, g, b = image.split()
        for variant, target in enumerate((image, Image.merge("RGB", (g, r, b)),
                                          image.transpose(Image.Transpose.TRANSPOSE),
                                          Image.merge("RGB", (r, b, g)))):
            stream = struct.pack("<4sIII", b"PRO1", variant, *target.size) + data[16:-8]
            stream += struct.pack("<I", zlib.crc32(target.tobytes()))
            check(sealed(stream), target)
    print("PASS SHC fallback and fitted payloads, all PRO1 transforms, RGB and RGBA C ABI")


def limits(folder):
    w, h = 256, 124
    for mode in ("RGB", "RGBA"):
        pixels = bytes(c & 255 for y in range(h) for x in range(w)
                       for c in (x, y, x+y, (x^y)*7)[:len(mode)])
        source, archive, out = [folder / (mode + ext) for ext in (".png", ".shc", "-out.png")]
        image = Image.frombytes(mode, (w, h), pixels)
        image.save(source)
        call(CLI, "pack", "fusion", source, archive)
        data = archive.read_bytes()
        check(data, image)
        low = dict(os.environ, SHC_MEMORY_BUDGET_MIB="1")
        info = subprocess.check_output([CLI, "info", archive], env=low, text=True)
        assert f"{w} × {h}" in info and mode in info and "FUS1" in info and "像素校验通过" not in info
        assert subprocess.run([CLI, "verify", archive], env=low, capture_output=True).returncode == 1
        # At 129 MiB this image leaves 16 KiB for file bytes. The SHC fits,
        # but budgeting the generated PNG as a second input would fail.
        assert len(data) <= 16 * 1024
        for budget in (128, 129):
            env = dict(os.environ, SHC_MEMORY_BUDGET_MIB=str(budget))
            res = subprocess.run([CLI, "unpack", archive, out], env=env, capture_output=True, text=True)
            if budget == 128:
                assert res.returncode == 1 and "内存" in res.stderr and not out.exists()
            else:
                assert res.returncode == 0, res.stderr
        assert out.stat().st_size > 16 * 1024
        with Image.open(out) as restored:
            assert (restored.mode, restored.size, restored.tobytes()) == (mode, image.size, pixels)

        # A valid file CRC does not guarantee the reconstructed pixels.
        # For SRA1 the penultimate word is the decoded alpha checksum.
        bad = bytearray(data)
        bad[-8] ^= 1
        archive.write_bytes(bad)
        call(CLI, "info", archive, success=False)
        bad = sealed(bytes(bad[:-4]))
        archive.write_bytes(bad)
        call(CLI, "info", archive)
        call(CLI, "verify", archive, success=False)
        dest = c.create_string_buffer(w*h*4)
        for decode in (LIB.shc_decode, LIB.shc_decode_rgba):
            assert decode(bad, len(bad), dest, len(dest), 1) == 7  # SHC_PIXEL_CHECKSUM
        if mode == "RGBA":
            inner = bytearray(data[:-4])
            inner[16+20] ^= 1
            archive.write_bytes(sealed(inner))
            call(CLI, "info", archive, success=False)
    print("PASS SHC metadata, file and pixel checksums, PNG verification under memory limits")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="shc-payload-") as folder:
        payloads(Path(folder))
        limits(Path(folder))
