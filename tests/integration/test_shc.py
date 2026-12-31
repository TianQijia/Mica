"""Exercise wrapper payloads, checksums and SHC inspection under a RAM cap."""
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib
from PIL import Image
from test_parity import call, PACK

ROOT = Path(__file__).resolve().parents[2]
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
        else:
            # The 337 × 251 RGB fixture exercises fitted predictors and
            # unequal strip heights. Compare complete SHCs from f530f10,
            # before switching to bounded rows for these CPU codecs.
            for stream, expected in (
                (data, "0043e24debff120b819ee4196c2ac921d687f4a5fbfdbf3dd796664a921cdd11"),
                (encode("dict"), "2f1d49a2ba5759eaefab660170745b703de08e52c0c51deba4023c562efce1af"),
                (encode("speed"), "15534adf2628fc78a0f1f732dbb9363f320d0901b076f37f69c939ab76b1229f"),
            ):
                assert hashlib.sha256(stream).hexdigest() == expected, stream[:4]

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


def neural_streams(folder):
    # Fixed RGB streams from the build before the PYM1/PYF1 source split.
    # The two pyramid readers share weights, while CXM keeps its own model.
    w, h = 27, 19
    image = Image.frombytes("RGB", (w, h), bytes(v & 255 for y in range(h) for x in range(w)
                                                for v in (x + 2*y, x ^ y, x*y)))
    source = folder / "neural.png"
    image.save(source)
    streams = []
    for mode, tag, digest in (
        ("context", b"SHC1", "08570a403d45ae66c337b57da1156b0513eeb38bbef421f095c1f7f4be0e2584"),
        ("cpu", b"PYM1", "0f0211b15e6bb355a3c39b610359601398efbb645de1ea56e1a1ba8e1593d78e"),
        ("fastcpu", b"PYF1", "f7ac3a951458f7b1fd04851f93a41318e2cc89ff7dc3ba1de811b894dc533f92"),
    ):
        target = folder / f"neural-{mode}.shc"
        call(CLI, "pack", mode, source, target)
        data = target.read_bytes()
        assert data[:4] == tag and hashlib.sha256(data).hexdigest() == digest, mode
        streams.append(data)
    # Interleave calls in one decoder process to expose overwritten weights.
    for index in (0, 1, 2, 0, 2, 1):
        check(streams[index], image)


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
    if os.name == "nt":
        # Verify shc.dll reads live Win32 SetEnvironmentVariableW updates and
        # shc.exe safely handles argc == 0.
        kernel = c.WinDLL("kernel32", use_last_error=True)
        kernel.SetEnvironmentVariableW.argtypes = (c.c_wchar_p, c.c_wchar_p)
        kernel.SetEnvironmentVariableW.restype = c.c_int
        sample = folder / "live-budget.png"
        Image.new("RGB", (w, h), (10, 20, 30)).save(sample)
        live = folder / "live-budget.shc"
        call(CLI, "pack", "fusion", sample, live)
        raw = live.read_bytes()
        buf = c.create_string_buffer(w * h * 3)
        try:
            assert kernel.SetEnvironmentVariableW("SHC_MEMORY_BUDGET_MIB", "1")
            assert LIB.shc_decode(raw, len(raw), buf, len(buf), 1) == 8  # SHC_OUT_OF_MEMORY
        finally:
            kernel.SetEnvironmentVariableW("SHC_MEMORY_BUDGET_MIB", None)
        assert LIB.shc_decode(raw, len(raw), buf, len(buf), 1) == 0

        from ctypes import wintypes as wt
        class Startup(c.Structure):
            _fields_ = [("cb", wt.DWORD), ("r1", wt.LPWSTR), ("desk", wt.LPWSTR),
                        ("title", wt.LPWSTR), ("opt", wt.DWORD * 8), ("show", wt.WORD),
                        ("r2", wt.WORD), ("ptr", wt.LPVOID), ("std", wt.HANDLE * 3)]
        class Proc(c.Structure):
            _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("pid", wt.DWORD), ("tid", wt.DWORD)]
        si, pi = Startup(cb=c.sizeof(Startup)), Proc()
        empty_cmd = c.create_unicode_buffer("")
        assert kernel.CreateProcessW(str(CLI), empty_cmd, None, None, False,
                                     0x08000000, None, None, c.byref(si), c.byref(pi))
        try:
            assert kernel.WaitForSingleObject(pi.hProcess, 10000) == 0
            code = wt.DWORD()
            assert kernel.GetExitCodeProcess(pi.hProcess, c.byref(code)) and code.value == 0
        finally:
            kernel.CloseHandle(pi.hThread)
            kernel.CloseHandle(pi.hProcess)
    print("PASS SHC metadata, file and pixel checksums, PNG verification under memory limits")


def still_codecs(folder):
    presets = {"jxl1": (b"JXL1", 1), "jxl": (b"JXL1", 3),
               "jxl3": (b"JXL1", 3), "jxl7": (b"JXL1", 7), "webp": (b"WBP1", 0)}
    w, h = 148, 129
    rgba = Image.frombytes("RGBA", (w, h), bytes(
        c & 255 for y in range(h) for x in range(w) for c in (x+1, y+3, x^y, x%4*85)))
    rgb = rgba.convert("RGB")
    for img in (rgb, rgba):
        path = folder / f"pixels-{img.mode}.png"
        img.save(path)
        sizes = {}
        for mode in ("fusion", *presets, "auto"):
            dest = path.with_suffix(f".{mode}.shc")
            call(CLI, "pack", mode, path, dest)
            data = dest.read_bytes()
            check(data, img)
            call(CLI, "verify", dest)
            info = call(CLI, "info", dest)
            inner = data[16:16+struct.unpack_from("<I", data, 4)[0]] if img is rgba else data
            if mode in presets:
                tag, effort = presets[mode]
                assert struct.unpack_from("<4sIII", inner) == (tag, effort, w, h)
                assert tag in info and (not effort or f"e{effort}".encode() in info)
                out = dest.with_suffix(".png")
                call(CLI, "unpack", dest, out)
                with Image.open(out) as restored:
                    assert restored.convert("RGBA").tobytes() == img.convert("RGBA").tobytes()
                if img is rgb:
                    bad = path.with_suffix(".invalid.shc")
                    # Invalid preset, but recomputed CRC. Inspection and both
                    # decoders must agree before any pixels are returned.
                    bad.write_bytes(sealed(inner[:4]+struct.pack("<I", 9)+inner[8:-4]))
                    call(CLI, "info", bad, success=False)
                    call(CLI, "verify", bad, success=False)
                    iw, ih = c.c_uint(), c.c_uint()
                    assert LIB.shc_info(bad.read_bytes(), len(inner), c.byref(iw), c.byref(ih)) == 6
                    # Keep the area but swap the dimensions of the outer header.
                    bad.write_bytes(sealed(inner[:8]+struct.pack("<II", h, w)+inner[16:-4]))
                    call(CLI, "verify", bad, success=False)
            if mode in ("fusion", "jxl1", "jxl", "webp"):
                sizes[mode] = len(inner)
            if mode == "auto":
                assert inner[:4] in {b"FUS1", b"TUR1", b"SPD1", b"JXL1", b"WBP1"}
                assert len(inner)*50 <= min(sizes.values())*51

    # Test archive root and IMG1 records, including each JPEG XL effort.
    bmp, tiff = folder/"source.bmp", folder/"alpha.tiff"
    rgb.save(bmp)
    rgba.save(tiff)
    fast = folder/"original.shpack"
    call(PACK, "pack", "--fast", fast, bmp)
    for mode, (tag, effort) in presets.items():
        packed, out = folder/f"{mode}.shpack", folder/f"out-{mode}"
        call(PACK, "pack", "--cpu", "--independent", "--force-shc", "--codec", mode, packed, bmp, tiff)
        entries = {e["path"]: e for e in json.loads(call(PACK, "info", packed))["entries"]}
        assert entries[bmp.name]["kind"] == "SHC-"+tag.decode()
        assert entries[tiff.name]["kind"] == "SHC-IMG1"
        for row in entries.values():
            assert row["codec"] == tag.decode() and row.get("jxlEffort", 0) == effort, row
        call(PACK, "verify", packed)
        call(PACK, "unpack", packed, out)
        for f in (bmp, tiff):
            assert (out/f.name).read_bytes() == f.read_bytes()
        improved = folder/f"smaller-{mode}.shpack"
        call(PACK, "optimize", "--codec", mode, fast, improved)
        assert improved.stat().st_size <= fast.stat().st_size
        call(PACK, "verify", improved)
        call(PACK, "unpack", improved, out/"smaller")
        assert (out/"smaller"/bmp.name).read_bytes() == bmp.read_bytes()

    # Fast packs preserve the SHC as ordinary bytes for older Archive versions.
    transfer = folder/"transfer.shpack"
    files = (folder/"pixels-RGB.jxl.shc", folder/"pixels-RGB.webp.shc")
    call(PACK, "pack", "--fast", transfer, *files)
    assert all(row["kind"] in ("store", "zstd") for row in json.loads(call(PACK, "info", transfer))["entries"])
    call(PACK, "unpack", transfer, folder/"transfer")
    assert all((folder/"transfer"/f.name).read_bytes() == f.read_bytes() for f in files)
    invalid = folder/"bad.shpack"
    for flags in (("--codec", "webm"), ("--fast", "--codec", "jxl"), ("--codec", "jxl6")):
        call(PACK, "pack", *flags, invalid, bmp, success=False)
        assert not invalid.exists()
    wide = folder / "wide.png"
    Image.new("RGB", (16384, 1)).save(wide)
    call(CLI, "pack", "webp", wide, folder/"wide.shc", success=False)
    call(CLI, "pack", wide, folder/"auto-wide.shc")
    assert (folder/"auto-wide.shc").read_bytes()[:4] != b"WBP1"
    print("PASS JPEG XL, WebP, automatic selection, C ABI, SHPACK, IMG1 and optimization")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="shc-payload-") as folder:
        payloads(Path(folder))
        neural_streams(Path(folder))
        limits(Path(folder))
        still_codecs(Path(folder))
