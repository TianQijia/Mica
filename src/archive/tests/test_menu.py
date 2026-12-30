"""Exercise the same menu keys in Studio and Archive, including actual payloads."""
import json
import tempfile
from pathlib import Path
from PIL import Image
from test_parity import call, PACK, SHC

# The two policies may emit more than one kind. Variants share a wire type.
MODES = {
    "auto": None, "speed": "SPD1", "fusion": "FUS1", "dict": "DIC1", "hue": "HUE1",
    "vivid": "VIV1", "turbo": "TUR1", "archive": ("FUS1", "QCH1"), "gpufit": "MGD1",
    "jxl1": "JXL1", "jxl": "JXL1", "jxl7": "JXL1", "webp": "WBP1",
    "quick": "QCH1", "quality": "QCH1", "light": "QCH1",
    "chroma": "CHR1", "pro": "PRO1", "fitted": "FIT1", "prism": "PRI1",
    "dense": "DEN1", "context": "SHC1", "fastgpu": "PYF1", "fastcpu": "PYF1",
    "gpu": "PYM1", "cpu": "PYM1",
}
GPU = {"hue", "vivid", "gpufit", "fastgpu", "gpu"}


def check_palette(root):
    # This smooth ramp fits in a palette, but QCH1 Fine predicts it much
    # better. A palette alone cannot justify skipping the second encoder.
    source = root / "ramp.bmp"
    image = Image.new("RGB", (64, 64))
    image.putdata([(x+y, (x+y)//2, (x+y)//4) for y in range(64) for x in range(64)])
    image.save(source)
    streams = {}
    for mode in ("fusion", "quality", "archive"):
        dest = root / ("ramp-" + mode + ".shc")
        call(SHC, "pack", mode, source, dest)
        streams[mode] = dest.read_bytes()
    assert len(streams["quality"]) < len(streams["fusion"])
    assert streams["archive"] == streams["quality"]
    package = root / "ramp.shpack"
    call(PACK, "pack", "--cpu", "--codec", "archive", "--force-shc", package, source)
    record, = json.loads(call(PACK, "info", package))["entries"]
    assert record["codec"] == "QCH1" and record["stored"] == len(streams["quality"])
    call(PACK, "unpack", package, root / "ramp")
    assert (root / "ramp" / source.name).read_bytes() == source.read_bytes()


def check(root):
    check_palette(root)
    features = set(call(PACK, "--gpu-features").decode().split())
    gpu = "gpufit" in features
    if gpu:
        assert features - {"gpu-zstd"} == GPU | {"delta"}
    else:
        assert not features
    names = [line.split()[0] for line in call(PACK, "--codecs").decode().splitlines()
             if line.startswith("  ") and line.split()[0] in MODES and " / " not in line]
    assert names == list(MODES), names
    bmp, tiff = root/"色彩.bmp", root/"透明.tiff"
    image = Image.new("RGB", (137, 113))
    image.putdata([(x+2, y, (x+y) % 251) for y in range(113) for x in range(137)])
    image.save(bmp)
    image.putalpha(Image.frombytes("L", image.size, bytes((x % 4)*85 for x in range(137*113))))
    image.save(tiff)
    for mode, tag in MODES.items():
        package, stream, out = root/(mode+".shpack"), root/(mode+".shc"), root/mode
        if mode in GPU:
            call(PACK, "pack", "--cpu", "--codec", mode, package, bmp, success=False)
            assert not package.exists()
            if not gpu:
                continue
        call(SHC, "pack", mode, bmp, stream)
        call(SHC, "verify", "cpu", stream)
        actual = stream.read_bytes()[:4].decode()
        if tag:
            assert actual in (tag if isinstance(tag, tuple) else (tag,)), (mode, actual)
        call(PACK, "pack", "--independent", "--force-shc", "--codec", mode, package, bmp, tiff)
        records = {row["path"]: row for row in json.loads(call(PACK, "info", package))["entries"]}
        assert records[bmp.name]["kind"] == "SHC-"+records[bmp.name]["codec"]
        assert records[tiff.name]["kind"] == "SHC-IMG1"
        for row in records.values():
            if tag:
                assert row["codec"] == actual, (mode, row)
            assert row.get("jxlEffort") == {"jxl1": 1, "jxl": 3, "jxl7": 7}.get(mode)
        if mode in ("light", "quick", "quality", "archive"):
            # All three QCH1 effort levels have the same magic.
            assert records[bmp.name]["stored"] == stream.stat().st_size
        call(PACK, "verify", package)
        call(PACK, "unpack", package, out)
        for src in (bmp, tiff):
            assert (out/src.name).read_bytes() == src.read_bytes()
    assert (root/"archive.shc").read_bytes() == min(
        ((root/(mode+".shc")).read_bytes() for mode in ("fusion","quality")), key=len)
    for name, flags in [("fast", ["--fast"]), ("balanced", []), ("max", ["--max", "--budget", "1"])]:
        package = root/(name+".shpack")
        events = []
        call(PACK, "pack", "--cpu", *flags, package, bmp, progress=events)
        row, = json.loads(call(PACK, "info", package))["entries"]
        trials = [e[4] for e in events if e[4].startswith("试压 ")]
        if name == "fast":
            assert not trials and row["kind"] in ("zstd", "store")
        elif name == "max":
            assert "双路选优" in trials[0] and row["stored"] <= (root/"archive.shc").stat().st_size
        else:
            samples = [e[4] for e in events if e[4].startswith("抽样 ")]
            assert samples == ["抽样 SPD1", "抽样 FUS1", "抽样 DIC1", "抽样 TUR1"], samples
            assert trials and row["codec"] in ("SPD1", "FUS1", "DIC1", "TUR1")
        call(PACK, "verify", package)
        call(PACK, "unpack", package, root/name)
        assert (root/name/bmp.name).read_bytes() == bmp.read_bytes()
    if gpu:
        # A 256 x 256 picture crosses the GPU training threshold.
        large = root/"eligible.bmp"
        image.convert("RGB").resize((256, 256)).save(large)
        events = []
        package = root/"balanced-gpu.shpack"
        call(PACK, "pack", "--gpu", package, large, progress=events)
        samples = [e[4].split()[-1] for e in events if e[4].startswith("抽样 ")]
        assert samples == ["SPD1", "FUS1", "DIC1", "HUE1", "VIV1", "TUR1"], samples
        call(PACK, "verify", package)
        call(PACK, "unpack", package, root/"balanced-gpu")
        assert (root/"balanced-gpu"/large.name).read_bytes() == large.read_bytes()
    better = root/"optimized.shpack"
    call(PACK, "optimize", "--codec", "turbo", root/"fast.shpack", better)
    call(PACK, "verify", better)
    call(PACK, "unpack", better, root/"after")
    assert (root/"after"/bmp.name).read_bytes() == bmp.read_bytes()
    print("PASS shared menu, actual streams, hidden RGB, exact files and three presets",
          "(26 options)" if gpu else "(21 CPU options)")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(Path(folder))
