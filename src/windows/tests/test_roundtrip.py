"""Exercise the packaged Studio CLI, the independent C DLL and GPU/CPU interchange."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
from PIL import Image

CPU = ("auto", "fusion", "speed", "archive", "dict", "quick", "quality", "light", "pro",
       "fitted", "turbo", "prism", "chroma", "dense", "context", "cpu", "fastcpu",
       "jxl1", "jxl", "jxl7", "webp")
GPU = {"gpufit": b"MGD1", "vivid": b"VIV1", "hue": b"HUE1", "gpu": b"PYM1", "fastgpu": b"PYF1"}


def run(exe, *args, device="cpu", success=True):
    result = subprocess.run([exe, *args], capture_output=True, env=dict(os.environ, MICA_GPU=device))
    assert result.returncode == (0 if success else 1), (exe, args, result.returncode, result.stderr.decode())
    return result.stdout


def test(folder, writer, reader, devices):
    w, h = 257, 149
    pixels = bytes(v & 255 for y in range(h) for x in range(w)
                   for v in (x + 3*y + 7, x ^ y, x*y + 1, (x & 3) * 85))
    image = Image.frombytes("RGBA", (w, h), pixels)
    src = folder / "有透明色 🪟.png"
    image.save(src)
    encode, decode = writer / "shc.exe", reader / "shc.exe"
    c_api = reader / "shc_example.exe"

    def roundtrip(mode, device):
        dest = folder / f"样本 {device}-{mode}.shc"
        png = dest.with_suffix(".png")
        report = run(encode, "pack", mode, src, dest, device=device)
        stream = dest.read_bytes()
        assert stream.startswith(b"SRA1")
        if mode in GPU:
            assert stream[16:20] == GPU[mode]
            if mode in ("gpufit", "vivid", "hue"):
                assert b"GPU" in report, report
        run(decode, "verify", dest)
        run(decode, "unpack", dest, png)
        with Image.open(png) as restored:
            assert restored.size == image.size and restored.mode == "RGBA"
            assert restored.tobytes() == pixels
        # Use a matching-architecture client even when Python is 64 bit.
        assert run(c_api, dest, "--rgba") == pixels
        return stream

    reference = {mode: roundtrip(mode, "cpu") for mode in CPU}
    assert not run(writer / "shpack.exe", "--gpu-features", device="cpu").strip()
    assert run(c_api, folder / "样本 cpu-fusion.shc") == image.convert("RGB").tobytes()
    before = src.read_bytes()
    run(encode, "pack", "auto", src, src, success=False)
    run(decode, "unpack", folder / "样本 cpu-auto.shc", src, success=False)
    assert src.read_bytes() == before
    run(encode, "pack", "gpu", src, folder / "disabled.shc", success=False)
    assert not (folder / "disabled.shc").exists()
    print(f"PASS {writer.parent.name} -> {reader.parent.name}: {len(CPU)} CPU modes, C ABI and no overwrite")
    for gpu in devices:
        listing = run(encode, "--devices", device=gpu)
        assert listing == run(writer / "shpack.exe", "--devices", device=gpu)
        features = run(writer / "shpack.exe", "--gpu-features", device=gpu).split()
        if not re.search(rb"^\d+\s+.+ \[active\]$", listing, re.MULTILINE):
            assert not features
            print(f"SKIP {gpu}, no active hardware")
            continue
        assert set(features) == {key.encode() for key in GPU} | {b"delta", b"gpu-zstd"}
        for mode in GPU:
            stream = roundtrip(mode, gpu)
            if mode in ("gpu", "fastgpu"):
                assert stream == reference[mode.replace("gpu", "cpu")]
                run(encode, "verify", "gpu", folder / f"样本 {gpu}-{mode}.shc", device=gpu)
        print(f"PASS {gpu}: {len(GPU)} hardware modes, CPU decoding, PYM1 and PYF1 bitstreams")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("writer", type=Path)
    parser.add_argument("--reader", type=Path)
    parser.add_argument("--gpu", action="append", default=[])
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="mica-") as tmp:
        test(Path(tmp), args.writer, args.reader or args.writer, args.gpu)
