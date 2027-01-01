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


def exercise(opt, work):
    def invoke(*args, tool=opt.mica, fail=False, device=opt.backend):
        result = run([tool, *args], cwd=work, capture_output=True, timeout=120,
                     env={**os.environ, "MICA_GPU": device})
        assert result.returncode in ((1, 2) if fail else (0,)), (
            args, result.returncode, result.stdout, result.stderr)
        return result.stdout

    def metadata(name, command="inspect"):
        data = json.loads(invoke(command, "--json", name, device="invalid"))
        assert data["contentVerified"] is False and data["version"] == 1, data
        return data

    assert b"inspect" in invoke("--help")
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
    invoke("pack", "--jobs", "2", "--backend", opt.backend, "--", "--exact.GSC",
           png, device="invalid")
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
    invoke("verify", image)
    invoke("unpack", image, "copy.png")
    assert (work / "copy.png").read_bytes() == raw
    invoke("unpack", image, "copy.png", fail=True)
    invoke("verify", image, tool=opt.shc, device="cpu")
    invoke("pack", "--pixels", "frame.gsc", png)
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
    invoke("verify", "damaged.gsc", fail=True)
    invoke("unpack", "damaged.gsc", "damaged.png", fail=True)
    assert not (work / "damaged.png").exists()
    (work / "short.gsc").write_bytes(damaged[:67])
    invoke("inspect", "short.gsc", fail=True)
    print(opt.backend, "GSC1 inspection, originals, raster, damaged input PASS", flush=True)

    invoke("pack", "--batch", "--jobs", "3", "frames", source / "images")
    invoke("unpack", "--batch", "frames", "restored")
    assert tree(work / "restored") == tree(source / "images")
    invoke("pack", "--cpu-jpeg", "mixed.gsa", source)
    archive = work / "renamed.gsc"
    (work / "mixed.gsa").rename(archive)
    listing = metadata(archive, "list")
    assert listing == metadata(archive) and listing["format"] == "GSA1"
    assert {e["path"] for e in listing["entries"]} == set(tree(source))
    invoke("list", archive, device="invalid")
    invoke("verify", archive, tool=opt.shpack, device="cpu")
    invoke("verify", archive)
    invoke("unpack", archive, "restored-all")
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
    invoke("verify", "damaged.gsa", fail=True)
    invoke("unpack", "damaged.gsa", "blocked", fail=True)
    assert not (work / "blocked").exists()
    print(opt.backend, "GSC1 batch, GSA1 mixed, multiple selection and rollback PASS", flush=True)

    for args in (("pack", "wrong.shpack", source), ("pack", "wrong.gsc", source, source),
                 ("pack", "--jobs", "0", "wrong.gsa", source), ("verify", archive, "member"),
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
