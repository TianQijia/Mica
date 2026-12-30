"""Check fixture selection, metrics and pixel/byte round trips without a corpus download."""
import csv
import io
import json
import math
from pathlib import Path
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory

from PIL import Image
import menu_scores
from hosted import MODES, check_trials
from record import export, mark_frontier, tables

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
from benchmark_qoi import CANDIDATES, entropy, histogram


def check_menu(tmp):
    # Recreate the four M4 report inputs from saved summaries. The sample
    # includes all 25 modes, so it could mask even a whole missing full batch.
    assert set(CANDIDATES) == menu_scores.REQUIRED["full"]
    mac = menu_scores.PLATFORMS["macos"]
    with mac.extra.open(encoding="utf-8", newline="") as stream:
        full = {r["mode"]: r for r in csv.DictReader(stream) if r["subset"] == "full"}
    sample_csv = mac.sample / "images.csv"
    with sample_csv.open(encoding="utf-8", newline="") as stream:
        sample = {r["mode"]: r for r in csv.DictReader(stream) if r["subset"] == "full"}
    assert set(sample) == set(menu_scores.ORDER)

    def report(name, keys, platform="macos"):
        rows = sample if name == "sample" else full
        ref = menu_scores.PLATFORMS[platform]
        counts = dict(zip(("images", "pixels", "png_bytes"), menu_scores.TOTALS[name]))
        comparison = {k: dict(counts, **{m: float(rows[k][m]) for m in menu_scores.METRICS}) for k in keys}
        return dict(counts, per_group=1 if name == "sample" else None,
                    manifest_sha256=menu_scores.SETS[name][2], runs=1, warmup=False,
                    environment={"chip": ref.chip, "machine": ref.arch, platform: "test",
                                 "gpu_selector": "cpu"}, comparison=comparison)

    pair = report("full", ["speed", "fusion"])
    other = report("full", ["fitted", "dict", "prism", "pro"])
    wrappers = report("full", ["jxl1", "jxl", "jxl7", "webp"])
    small = report("sample", sample)

    def render(*parts, platform="macos"):
        paths = []
        for i, data in enumerate(parts):
            path = tmp/f"menu-{i}.json"
            path.write_text(data if isinstance(data, str) else json.dumps(data), encoding="utf-8")
            paths.append(path)
        return menu_scores.render(paths, platform)

    for path, text in render(pair, other, wrappers, small).items():
        assert text == path.read_text(encoding="utf-8"), path

    def reject(*parts, platform="macos"):
        try:
            render(*parts, platform=platform)
        except ValueError:
            return
        raise AssertionError("Accepted incomplete or inconsistent menu scores")

    reject(pair, other, small)
    reject(pair, wrappers, small)
    reject(pair, other, wrappers, small, pair)
    reject(json.dumps(pair).replace('"speed":', '"speed": {}, "speed":'), other, wrappers, small)
    reject(pair, other, wrappers, dict(small, images=12))
    for missing in ("fusion", "context"):
        reject(pair, other, wrappers, report("sample", sample.keys() - {missing}))
    for bad in ({"pixels": 123}, {"encode_ms": 0}, {"output_bytes": 1.5}):
        partial = report("full", ["speed", "fusion"])
        partial["comparison"]["speed"].update(bad)
        reject(partial, other, wrappers, small)
    with menu_scores.PLATFORMS["windows"].extra.open(encoding="utf-8", newline="") as stream:
        full = {r["mode"]: r for r in csv.DictReader(stream) if r["subset"] == "full"}
    win_pair = report("full", ["speed", "fusion"], "windows")
    win_wrap = report("full", ["jxl1", "jxl", "webp"], "windows")
    for path, text in render(win_pair, win_wrap, platform="windows").items():
        assert text == path.read_text(encoding="utf-8"), path
    reject(win_pair, win_wrap)
    reject(pair, win_wrap, platform="windows")
    reject(win_pair, platform="windows")
    reject(win_pair, win_wrap, small, platform="windows")
    for platform in menu_scores.PLATFORMS:
        measured, short = menu_scores.load(platform)
        assert (len(measured), len(short)) == ((19, 7) if platform == "macos" else (14, 5))
        assert measured["fusion"]["scores"] == short["fusion"]["scores"] == [100, 100, 100]
        assert all("front" not in r for r in short.values())
        assert sum("0,0,0" in line for line in menu_scores.entries(measured, short)) == (
            0 if platform == "macos" else 7)
    print("PASS per-platform score tables, complete inputs and rejection of mixed hosts")


def fixture(path):
    # The two admitted PNGs share a group, only one has visible transparency.
    rgb = Image.frombytes("RGB", (31, 29), bytes((i*73+i//5) % 256 for i in range(31*29*3)))
    rgba = rgb.convert("RGBA")
    rgba.putpixel((7, 9), (111, 33, 51, 0))
    cases = [rgb, rgba, Image.new("I;16", (9, 9)), Image.new("RGB", (16384, 1))]
    with tarfile.open(path, "w") as tar:
        for idx, image in enumerate(cases):
            buf = io.BytesIO()
            image.save(buf, format="PNG")
            info = tarfile.TarInfo(f"images/icon_64/{idx}.png")
            info.size = buf.tell()
            buf.seek(0)
            tar.addfile(info, buf)


def check(tmp):
    check_menu(tmp)
    bins = [0]*256
    histogram(bins, bytes(range(256)))
    assert bins == [1]*256 and entropy(bins) == 8
    assert entropy([0, 300]) == 0
    tar = tmp / "sample.tar"
    fixture(tar)
    def run(script, *flags):
        subprocess.run([sys.executable, "-B", SCRIPTS / script, tar, "--all", *flags],
                       check=True, stdout=subprocess.DEVNULL)
    modes = "turbo speed fusion light quick quality archive chroma fitted prism pro dict jxl1 jxl jxl7 webp".split()
    assert set(CANDIDATES) == set(modes) | {"vivid", "hue", "metalfit"}
    assert set(modes) == set(MODES["sample"]) - {"jpeg-q75", "png", "jxl-e1", "jxl-e3", "jxl-e7", "webp-z4"}
    modes.extend(["cpu", "fastcpu", "dense", "context"])
    refs = "png jxl-e1 jxl-e3 jxl-e7 webp-z4 jpeg-q75".split()
    run("benchmark-images.py", "--warmup", "--runs", "2", "--modes", *modes, *refs,
        "--json", tmp/"images.json", "--csv", tmp/"images.csv")
    run("benchmark-archive.py", "--jobs", "1", "--budget", "1", "--json", tmp/"archive.json")
    run("benchmark_qoi.py", "--modes", *modes, "--csv", tmp/"cli.csv")
    single = json.loads((tmp/"images.json").read_text())
    pack = json.loads((tmp/"archive.json").read_text())
    assert all(single[k] == pack[k] for k in ("manifest_sha256", "images", "pixels", "png_bytes"))
    assert single["images"] == 2 and single["pixels"] == 2*31*29
    assert set(single["comparison"]) == set(modes + refs) - {"jpeg-q75"}
    for rows in (single["opaque"], single["opaque_groups"]["icon_64"]):
        assert all(r["images"] == 1 for r in rows.values())
        assert rows["jpeg-q75"]["rgb_psnr_db"] > 0 and "front" not in rows["jpeg-q75"]
    assert any(row["front"] for row in single["comparison"].values())
    for name, row in single["comparison"].items():
        assert sum(row["routes"].values()) == 4 and row["images"] == 2, name
        assert math.isclose(row["bpp"], 8*row["output_bytes"]/single["pixels"])
        assert 0 < row["h0_bits_per_byte"] <= 8
    for mode in ("fast", "balanced", "max"):
        row, = pack["results"][mode]
        assert sum(row["kinds"].values()) == row["verified_files"] == 2
        assert math.isclose(row["pack_ms_per_image"], 500*row["pack_s"])
        assert math.isclose(row["bpp"], 8*row["archive_bytes"]/pack["pixels"])
    result = tmp / "record"
    export(tmp, result)
    for name, count in (("images", 2*len(modes+refs)-1), ("groups", 2*len(modes+refs)-1), ("archive", 3)):
        with (result/f"{name}.csv").open(encoding="utf-8", newline="") as file:
            rows = list(csv.DictReader(file))
        assert len(rows) == count and all(None not in row for row in rows)
        if name == "archive":
            assert all(row["verified_files"] == "2" for row in rows)
        else:
            assert rows[-1]["mode"] == "jpeg-q75" and rows[-1]["front"] == ""
    try:
        tables(single, dict(pack, manifest_sha256="0"*64))
    except ValueError as error:
        assert "manifest_sha256" in str(error)
    else:
        raise AssertionError("A different archive corpus must not be paired with this image run")
    with (tmp/"images.csv").open() as f:
        results = list(csv.DictReader(f))
    assert len(results) == 2*(2*len(single["comparison"])+1)
    first = [row for row in results if row["run"] == "1"]
    check_trials(first, set(modes+refs), single["manifest_sha256"])
    try:
        check_trials(first[:-1], set(modes+refs), single["manifest_sha256"])
    except ValueError:
        pass
    else:
        raise AssertionError("A partial hosted trial log was accepted")
    # A winner in a single job can be dominated when jobs are combined.
    combined = {key: dict(output_bytes=size, encode_ms=2, decode_ms=1, front=True)
                for key, size in (("a", 12), ("b", 10), ("c", 10))}
    mark_frontier(combined)
    assert [r["front"] for r in combined.values()] == [False, True, True]
    with (tmp/"cli.csv").open() as f:
        cli = {(r["path"], r["mode"]): r["shc_bytes"] for r in csv.DictReader(f)}
    for r in results:
        if r["mode"] in modes:
            assert cli[r["path"], r["mode"]] == r["output_bytes"]
    print("PASS common corpus, JPEG subset, SHC sizes, elapsed-time units, byte entropy and archive totals")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="mica-bench-test-") as folder:
        check(Path(folder))
