"""Exercise real CLI argument order, read compatibility and rollback."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from viewer_fixtures import create
from image_reference import read_png


def tree(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() if p.is_file() else None
            for p in root.rglob("*")}


def check_progress(stderr, operation, fail, batch_size, expected_names):
    events = [line.split("\t") for line in stderr.decode("utf-8").splitlines()
              if line.startswith("SHP_PROGRESS\t")]
    assert events and all(len(row) == 6 and row[4] for row in events), stderr
    if expected_names is not None:
        assert {row[5] for row in events if row[5]} == expected_names, stderr
    values = [int(row[1]) for row in events]
    assert values[0] == 0 and values == sorted(values), events
    assert all(0 <= percent < 100 for percent in values[:-1]), events
    assert 0 <= values[-1] <= 100 and (values[-1] == 100) == (not fail), events
    terminal = {"pack": {"编码完成", "打包并校验完成"},
                "unpack": {"导出完成", "解压完成"}, "verify": {"校验通过"}}
    assert events[-1][4] in ({"失败"} if fail else terminal[operation]), events
    counts = [(int(row[2]), int(row[3])) for row in events]
    assert all(0 <= done <= total for done, total in counts), events
    if batch_size:
        done = [n for n, total in counts if total == batch_size]
        assert done and done == sorted(done) and done[-1] == batch_size, events
        assert any(0 < n < batch_size for n in done), events


def exercise(opt, work):
    def invoke(*args, tool=opt.mica, fail=False, device=opt.backend, progress=False,
               batch_size=None, text_meter=False, expected_names=None):
        result = run([tool, *args], cwd=work, capture_output=True, timeout=120,
                     env={**os.environ, "MICA_GPU": device, "SHPACK_PROGRESS": "1" if progress else "0"})
        assert result.returncode in ((1, 2) if fail else (0,)), (
            args, result.returncode, result.stdout, result.stderr)
        assert b"SHP_PROGRESS\t" not in result.stdout
        if progress:
            check_progress(result.stderr, args[0], fail, batch_size, expected_names)
        elif b"SHP_PROGRESS\t" in result.stderr:
            raise AssertionError(("Unexpected machine progress", args, result.stderr))
        if text_meter:
            assert b"100%" in result.stderr, (args, result.stderr)
        return result.stdout

    def metadata(name, command="inspect"):
        data = json.loads(invoke(command, "--json", name, device="invalid"))
        assert data["contentVerified"] is False and data["version"] == 1, data
        return data

    assert b"inspect" in invoke("--help")
    version = (Path(__file__).resolve().parents[2] / "VERSION").read_text("ascii").strip()
    for tool, expected in ((opt.mica, f"Mica {version}"), (opt.shc, f"Mica Studio {version} (SHC)"),
                           (opt.shpack, f"Mica Archive {version}")):
        assert invoke("--version", tool=tool, device="invalid").decode().strip() == expected
    invoke("--version", "unexpected", fail=True)
    devices = json.loads(invoke("devices", "--backend", opt.backend, device="invalid"))
    assert devices["selected"] == opt.backend, devices
    assert json.loads(invoke("devices", "--cpu"))["selected"] == "cpu"
    invoke("devices", "--backend", "auto", "--cpu", fail=True)
    source = create(work)
    (source / "--cuda").write_bytes(b"member")
    (source / "目录").mkdir()
    (source / "目录/记录").write_bytes(b"unicode")
    png = source / "images/a.png"
    raw = png.read_bytes()
    shape = (int.from_bytes(raw[16:20], "big"), int.from_bytes(raw[20:24], "big"), 3)
    pixels = read_png(raw, *shape)
    invoke("pack", "--jobs", "2", "--progress", "--backend", opt.backend, "--", "--exact.GSC",
           png, device="invalid", progress=True)
    before_rename = json.loads(invoke("inspect", "--json", "--", "--exact.GSC", device="invalid"))
    image = work / "image.bin"
    (work / "--exact.GSC").rename(image)
    info = metadata(image)
    assert info["format"] == "GSC1" and info["record"] == "SRC1" and info["headerBytes"] == 68
    assert info["original"] == len(raw) and info["packed"] == image.stat().st_size
    assert info["sha256"] == sha256(raw).hexdigest()
    assert (info["width"], info["height"]) == shape[:2] and info == before_rename
    invoke("inspect", image, device="invalid")
    invoke("list", image, fail=True)
    invoke("verify", image, progress=True)
    invoke("verify", "--progress", image, text_meter=True)
    invoke("unpack", "--progress", image, "copy.png", progress=True)
    assert (work / "copy.png").read_bytes() == raw
    invoke("unpack", image, "copy.png", fail=True)
    invoke("unpack", image, "--progress")
    assert (work / "--progress").read_bytes() == raw
    invoke("verify", image, tool=opt.shc, device="cpu")
    invoke("pack", "--pixels", "frame.gsc", png, progress=True)
    frame = metadata("frame.gsc")
    assert frame["record"] == "FRAME" and frame["headerBytes"] == 44 and frame["sha256"] is None
    invoke("unpack", "frame.gsc", "pixels.png")
    assert read_png((work / "pixels.png").read_bytes(), *shape) == pixels
    invoke("pack", "photo.gsc", source / "images/photo.jpg")
    jpeg = metadata("photo.gsc")
    assert jpeg["record"] == "IMG1" and jpeg["width"] is None and jpeg["height"] is None
    damaged = bytearray(image.read_bytes())
    damaged[-1] ^= 1
    (work / "damaged.gsc").write_bytes(damaged)
    assert metadata("damaged.gsc") == info
    invoke("verify", "--progress", "damaged.gsc", fail=True, progress=True)
    invoke("unpack", "damaged.gsc", "damaged.png", fail=True, progress=True)
    assert not (work / "damaged.png").exists()
    (work / "short.gsc").write_bytes(damaged[:67])
    invoke("inspect", "short.gsc", fail=True)
    print(opt.backend, "GSC1 inspection, originals, raster, damaged input PASS", flush=True)

    batch_size = len(tree(source / "images"))
    invoke("pack", "--batch", "--progress", "--jobs", "6", "frames", source / "images",
           progress=True, batch_size=batch_size)
    invoke("unpack", "--progress", "--batch", "--jobs", "6", "frames", "restored",
           progress=True, batch_size=batch_size)
    assert tree(work / "restored") == tree(source / "images")
    if os.name == "posix":
        # A literal backslash and a real TAB must have distinct spellings.
        names = {"plain 中文": "plain 中文", "a\tb": r"a\tb", r"a\tb": r"a\\tb",
                 "c\nd": r"c\nd", "e\rf": r"e\rf", "g\x1bh": r"g\u001Bh",
                 "i\u0085j": r"i\u0085j", "k\u2028l\u2029": r"k\u2028l\u2029"}
        unusual = work / "unusual"
        unusual.mkdir()
        for stem in names:
            (unusual / (stem + ".png")).write_bytes(raw)
        for op, first, second, suffix in (("pack", "escaped", "unusual", ".gsc"),
                                          ("unpack", "escaped", "unescaped", ".png")):
            invoke(op, "--batch", "--progress", first, second, progress=True,
                   expected_names={stem + suffix for stem in names.values()})
        assert tree(unusual) == tree(work / "unescaped")
    invoke("pack", "--pixels", "--batch", "--jobs", "6", "pixel-frames", source / "images",
           progress=True, batch_size=2)
    invoke("unpack", "--batch", "--jobs", "6", "pixel-frames", "pixel-out",
           progress=True, batch_size=2)
    assert read_png((work / "pixel-out/a.png").read_bytes(), *shape) == pixels
    (work / "frames/z.gsc").write_bytes(damaged)
    invoke("unpack", "--batch", "--jobs", "6", "frames", "broken-batch", fail=True, progress=True)
    assert not (work / "broken-batch").exists()
    invoke("pack", "--progress", "--cpu-jpeg", "mixed.gsa", source, progress=True)
    archive = work / "renamed.gsc"
    (work / "mixed.gsa").rename(archive)
    listing = metadata(archive, "list")
    assert listing == metadata(archive) and listing["format"] == "GSA1"
    assert {e["path"] for e in listing["entries"]} == set(tree(source))
    invoke("list", archive, device="invalid")
    invoke("verify", archive, tool=opt.shpack, device="cpu")
    invoke("verify", "--progress", archive, progress=True)
    invoke("verify", "--progress", archive, text_meter=True)
    invoke("unpack", archive, "restored-all", progress=True)
    assert tree(work / "restored-all") == tree(source)
    for target, tool in (("chosen", opt.mica), ("chosen-compat", opt.shpack)):
        invoke("unpack", "--jobs", "3", archive, target, "docs/a.txt", "docs/", "docs\\a.txt",
               "images/a.png", "images/b.png", "目录", "--cuda", tool=tool)
        assert tree(work / target) == {k: v for k, v in tree(source).items()
                                      if k.startswith(("docs", "目录")) or k in
                                      ("images", "images/a.png", "images/b.png", "--cuda")}
    for bad in ("", "/abs", "../escape", "absent", "docs/absent", "docs/../empty"):
        invoke("unpack", archive, "blocked", "docs", bad, fail=True)
        assert not (work / "blocked").exists()
    damaged = bytearray(archive.read_bytes())
    damaged[10] ^= 1
    (work / "damaged.gsa").write_bytes(damaged)
    invoke("verify", "damaged.gsa", fail=True, progress=True)
    invoke("unpack", "--progress", "damaged.gsa", "blocked", fail=True, progress=True)
    assert not (work / "blocked").exists()
    print(opt.backend, "GSC1 batch, GSA1 mixed, multiple selection and rollback PASS", flush=True)
    print(opt.backend, "GSC1, GSA1 and batch progress, success and failure statuses PASS", flush=True)

    for args in (("pack", "wrong.shpack", source), ("pack", "wrong.gsc", source, source),
                 ("pack", "--jobs", "0", "wrong.gsa", source), ("verify", archive, "member"),
                 ("pack", "--jobs", "1", "--jobs", "2", "wrong.gsa", source),
                 ("pack", "--progress", "--progress", "wrong.gsc", png),
                 ("pack", "--progress", "--progress", "wrong.gsa", source),
                 ("unpack", "--progress", "--progress", archive, "wrong.dir"),
                 ("verify", "--progress", "--progress", archive),
                 ("verify", "--progress", "--progress", image),
                 ("pack", "--pixels", "wrong.gsa", source), ("unpack", image, "wrong.png", "extra"),
                 ("list", "--backend", "cpu", archive), ("inspect", "--json", image, image)):
        invoke(*args, fail=True)
    assert not list(work.glob("wrong.*"))
    invoke("pack", "speed", png, "old.shc", tool=opt.shc, device="cpu")
    assert metadata("old.shc")["format"] == "SHC"
    invoke("verify", "old.shc")
    invoke("unpack", "old.shc", "old.png")
    assert read_png((work / "old.png").read_bytes(), *shape) == pixels
    invoke("pack", "--fast", "old.shpack", source, tool=opt.shpack, device="cpu")
    assert metadata("old.shpack", "list")["format"] == "SHPACK1"
    invoke("verify", "old.shpack")
    invoke("unpack", "old.shpack", "legacy")
    assert tree(work / "legacy") == tree(source)
    assert not list(work.rglob(".shpack.*"))
    print(opt.backend, "invalid commands and SHC/SHPACK1 compatibility PASS", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("mica", "shc", "shpack"):
        parser.add_argument(name, type=lambda p: Path(p).resolve())
    parser.add_argument("--backend", choices=("cpu", "cuda", "metal"), default="cpu")
    with TemporaryDirectory(prefix="mica-cli-") as tmp:
        exercise(parser.parse_args(), Path(tmp))
