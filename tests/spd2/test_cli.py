"""Native CPU CLI checks, optionally crossing two builds on a physical GPU."""
import argparse
import json
import os
import subprocess
from pathlib import Path
import re
from struct import unpack_from
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cuda"))
from image_reference import decode_image, read_png
from test_common_sources import FIXTURES
from test_interop import PRESETS, check, digest, original_png, raster, run, with_metadata
from test_source_exact import make_bmp
from test_tiff_native import classic


def tree(root):
    return {p.relative_to(root).as_posix(): digest(p.read_bytes()) if p.is_file() else None
            for p in root.rglob("*")}


def capabilities(cli, requested):
    data = json.loads(run(cli, "devices", device=requested))
    assert data["schema"] == 1 and data["requested"] == requested, data
    devices = {d["backend"]: d for d in data["devices"]}
    assert set(devices) == {"cpu", "metal", "cuda"} and devices["cpu"]["available"]
    for name, d in devices.items():
        assert d["name"] and (d["compiled"] or not d["available"])
        if not d["available"]:
            assert d["reason"]
            run(cli, "devices", "--backend", name, device="cpu", reject=True)
    auto = next(k for k in ("metal", "cuda", "cpu") if devices[k]["available"])
    assert data["selected"] == (auto if requested == "auto" else requested)
    assert json.loads(run(cli, "devices", "--backend", "cpu", device="invalid"))["selected"] == "cpu"
    run(cli, "devices", device="invalid", reject=True)
    return devices


def native(shc, shpack, root):
    devices = capabilities(shc, "auto")
    assert capabilities(shpack, "cpu") == devices
    source = root / "high-color.png"
    image = raster(257, 131, 4, ramp=True)
    source.write_bytes(with_metadata(image))
    for preset, flags in PRESETS:
        packets = []
        for jobs in ("1", "4"):
            name = root / f"{preset}-{jobs}.gsc"
            log = run(shc, "pack", "gsc1", "--jobs", jobs, "--pixels", *flags,
                      "--backend", "cpu", source, name, device="nvidia")
            packet = name.read_bytes()
            assert packet[:4] == b"GSC1" and b"SPD2 CPU" in log
            assert unpack_from("<I", packet, 4)[0] == (5 if not flags else 3), log
            if not flags:
                assert re.search(rb"fits=1 samples=[1-9]\d* nonzero=[1-9]\d*", log), log
                print(log.decode().strip(), "jobs", jobs, flush=True)
            assert decode_image(packet) == image
            run(shc, "verify", "--jobs", jobs, name, device="cpu")
            out = name.with_suffix(".png")
            run(shc, "unpack", "--jobs", jobs, "--backend", "cpu", name, out, device="auto")
            assert read_png(out.read_bytes(), *image[:3]) == image[3]
            packets.append(packet)
        assert packets[0] == packets[1], "thread count changed a CPU frame"
    broken = root / "broken.gsc"
    broken.write_bytes(packets[0][:55] + bytes([packets[0][55] ^ 1]) + packets[0][56:])
    for backend in ("auto", "cpu"):
        run(shc, "verify", broken, device=backend, reject=True)
        run(shc, "unpack", broken, root / "bad.png", device=backend, reject=True)
        assert not (root / "bad.png").exists()
    blocked = root / "blocked.gsc"
    for flags in (("--jobs", "0"), ("--backend", "bad"), ("--backend", "cpu", "--backend", "cpu")):
        run(shc, "pack", "gsc1", "--pixels", *flags, source, blocked, device="cpu", reject=True)
    for name in ("metal", "cuda", "nvidia"):
        if devices["cuda" if name == "nvidia" else name]["available"]:
            continue
        run(shc, "pack", "gsc1", "--pixels", source, blocked, device=name, reject=True)
        run(shpack, "pack", "--backend", name, blocked, source, device="cpu", reject=True)
    assert not blocked.exists()

    # Metadata is index-only by default, but an explicit unavailable
    # backend option must not be silently ignored. Invalid env is irrelevant
    # for default metadata reads. Preserve legacy D3D --devices on Windows.
    folder=root/"budget-source"
    folder.mkdir()
    (folder/"image.png").write_bytes(original_png(image,level=0))
    (folder/"ordinary.txt").write_bytes(b"Mica ordinary text\n"*4096)
    archive=root/"budget-mixed.gsa"
    for jobs in (1,4):
        if jobs!=1: archive=root/"budget-mixed4.gsa"
        result=subprocess.run([shpack,"pack","--backend","cpu","--jobs",str(jobs),archive,folder],
            env={**os.environ,"MICA_GPU":"auto","MICA_MIXED_STATS":"1"},capture_output=True,timeout=120)
        assert result.returncode==0,result.stderr
        lines=[line.decode() for line in result.stderr.splitlines() if line.startswith(b"MICA_MIXED_STATS")]
        assert len(lines)>=2,lines
        for line in lines:
            counters=dict(x.split("=") for x in line.split()[2:])
            outer,inner=int(counters["pipeline_jobs"]),int(counters["codec_jobs"])
            assert outer+inner-1==int(counters["job_budget"])<=jobs,(jobs,counters)
            assert counters["gpu"]=="0",counters
            assert int(counters["peak_workers"])<=max(1,outer-(2 if outer>=3 else 1)),counters
        print("CPU mixed bounded",jobs,"jobs",flush=True)
        run(shpack,"verify","--backend","cpu",archive)
    # Tiny PNG initializes the codec during candidate encoding but is stored
    # when the recipe is unprofitable. Pack readback shares the initialized
    # device; it must report the full ordinary pipeline and one inner owner,
    # not charge the idle image codec's old reservation a second time.
    raw_folder=root/"raw-budget-source"
    raw_folder.mkdir()
    (raw_folder/"tiny.png").write_bytes(original_png(raster(1,1,3),level=0))
    (raw_folder/"ordinary.txt").write_bytes(b"Mica ordinary text\n"*4096)
    raw_archive=root/"raw-budget.gsa"
    raw_env={**os.environ,"MICA_GPU":"auto","MICA_MIXED_STATS":"1"}
    raw_result=subprocess.run([shpack,"pack","--backend","cpu","--jobs","4",raw_archive,raw_folder],
                              env=raw_env,capture_output=True,timeout=120)
    assert raw_result.returncode==0,raw_result.stderr
    index=json.loads(run(shpack,"info",raw_archive,device="cpu"))
    assert {Path(x["path"]).name:x["kind"] for x in index["entries"]} == {
        "tiny.png":"CPU-STORE", "ordinary.txt":"CPU-ZSTD"},index
    assert b"SPD2 CPU" in raw_result.stdout, raw_result.stdout
    counters=[dict(x.split("=") for x in line.decode().split()[2:])
              for line in raw_result.stderr.splitlines() if line.startswith(b"MICA_MIXED_STATS gsa-verify ")]
    assert counters and all(int(x["pipeline_jobs"])==4 and int(x["codec_jobs"])==1
                            and int(x["job_budget"])==4 for x in counters),raw_result.stderr
    restored_raw=root/"raw-budget-restored"
    run(shpack,"unpack","--backend","cpu","--jobs","4",raw_archive,restored_raw,device="auto")
    assert tree(restored_raw)==tree(raw_folder)
    print("Stored PNG readback uses only ordinary pipeline, cap 4",flush=True)
    run(shpack,"info",archive,device="invalid")
    run(shpack,"list",archive,device="invalid")
    for name in ("metal","cuda"):
        if not devices[name]["available"]:
            for op in ("info","list"):
                run(shpack,op,"--backend",name,archive,device="cpu",reject=True)
    if os.name=="nt":
        for tool in (shc,shpack):
            legacy=run(tool,"--devices",device="cpu")
            assert legacy.strip() and b'"schema":1' not in legacy,legacy


def originals(writer, reader, work):
    shc, shpack, backend = writer
    read_shc, read_shpack, target = reader
    src = work / "src"
    (src / "原件").mkdir(parents=True)
    files = {
        "原件/原图.png": original_png(raster(517, 199, 4, 7), level=0),
        "tiny.png": original_png(raster(1, 1, 3)),
        "edge.png": with_metadata(raster(63, 65, ramp=True)),
        "bottom.bmp": make_bmp(513, 129, 24),
        "top.bmp": make_bmp(517, -137, 32),
        "little.tiff": classic("<", 3)[0],
        "big.tiff": classic(">", 4)[0],
        "picture.jpg": FIXTURES["same.JPEG"],
    }
    for name, raw in files.items():
        (src / name).write_bytes(raw)
    stale = "cpu" if backend != "cpu" else "invalid"
    for preset, flags in PRESETS:
        frames, out = work / (preset + "-frames"), work / (preset + "-out")
        run(shc, "pack", "gsc1", "--batch", "--jobs", "4", "--backend", backend,
            *flags, src, frames, device=stale)
        run(read_shc, "unpack", "--backend", target, "--jobs", "3", "--batch", frames, out, device="auto")
        assert tree(src) == tree(out), (tree(src).keys(), tree(out).keys())
        methods = set()
        for frame in frames.rglob("*.gsc"):
            packet = frame.read_bytes()
            assert packet[36:68].hex() in tree(src).values()
            methods.add(unpack_from("<I", packet, 8)[0])
            run(read_shc, "verify", frame, device=target)
        assert {0, 1, 3, 5}.issubset(methods), methods
        if not flags:
            assert 4 in methods
        print(backend, "to", target, preset, len(files), "exact batch, methods", sorted(methods), flush=True)
    (src / "empty").mkdir()
    (src / "原件/empty.txt").touch()
    (src / "doc.txt").write_bytes(b"mixed ordinary document\n" * 4096)
    for preset, flags in (*PRESETS, ("jpeg", ("--cpu-jpeg",))):
        arc, out = work / (preset + ".gsa"), work / (preset + "-archive")
        run(shpack, "pack", "--backend", backend, "--jobs", "4", *flags, arc, src, device=stale)
        data = arc.read_bytes()
        assert data.startswith(b"GSA1") and b"GPB1" in data and b"MPR1" in data
        info = json.loads(run(read_shpack, "info", arc, device=target))
        kinds = {e["kind"] for e in info["entries"]}
        assert {"GSC1-PNG", "GSC1-BMP", "GSC1-TIFF", "CPU-ZSTD"} <= kinds, kinds
        assert ("JER1-CPU" in kinds) == (preset == "jpeg"), kinds
        assert {e["path"]: e["sha256"] for e in info["entries"] if e["kind"] != "dir"} == {
            key: value for key, value in tree(src).items() if value is not None}
        run(read_shpack, "verify", "--jobs", "1", arc, device=target)
        run(read_shpack, "unpack", "--jobs", "4", arc, out, device=target)
        assert tree(src) == tree(out)
        damaged = work / (preset + "-broken.gsa")
        damaged.write_bytes(data[:10] + bytes([data[10] ^ 1]) + data[11:])
        run(read_shpack, "verify", damaged, device=target, reject=True)
        run(read_shpack, "unpack", damaged, work / "broken", device="auto", reject=True)
        assert not (work / "broken").exists()
        print(backend, "to", target, preset, "GSA1 SHA-256 and paths", sorted(kinds), flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("shc", type=Path)
    p.add_argument("shpack", type=Path)
    p.add_argument("--gpu", choices=("metal", "cuda"))
    p.add_argument("--gpu-shc", type=Path)
    p.add_argument("--gpu-shpack", type=Path)
    a = p.parse_args()
    cpu = a.shc, a.shpack, "cpu"
    with TemporaryDirectory(prefix="mica-spd2-") as tmp:
        native(a.shc, a.shpack, Path(tmp))
    pairs = [(cpu, cpu)]
    if a.gpu:
        gpu = a.gpu_shc or a.shc, a.gpu_shpack or a.shpack, a.gpu
        for tool in gpu[:2]:
            assert capabilities(tool, "auto")[a.gpu]["available"]
        pairs = [(cpu, gpu), (gpu, cpu)]
    for writer, reader in pairs:
        with TemporaryDirectory(prefix="mica-cross-") as tmp:
            check(*writer[:2], Path(tmp), backend=writer[2], reader=reader)
        print("PASS", writer[2], "to", reader[2], "10 pixel frames and 2 archives", flush=True)
        with TemporaryDirectory(prefix="mica-exact-") as tmp:
            originals(writer, reader, Path(tmp))


if __name__ == "__main__":
    main()
