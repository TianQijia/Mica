"""Selective extraction, shared image dependencies and maximum-mode choices."""
import hashlib
import io
import json
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
from unittest.mock import patch
from PIL import Image
from test_parity import PACK, SHC, call, digest


def entries(archive):
    return json.loads(call(PACK, "info", archive))["entries"]


def directories(root):
    src = root / "tree"
    parent = src / "read-only"
    (parent / "empty").mkdir(parents=True)
    (parent / "empty").chmod(0o751)
    (parent / "note").write_bytes(b"test")
    (src / "other").touch()
    parent.chmod(0o555)
    archive = root / "tree.shpack"
    try:
        call(PACK, "pack", archive, src)
        for name, selected in (("all", []), ("part", ["read-only///"]), ("file", ["read-only/note"])):
            out = root / name
            call(PACK, "unpack", archive, str(out)+"///", *selected)
            folder = out / parent.name
            assert folder.stat().st_mode & 0o777 == 0o555
            assert (folder / "note").read_bytes() == b"test"
            assert (out / "other").exists() == (name == "all")
            if name == "file":
                assert not (folder / "empty").exists()
            else:
                assert (folder / "empty").stat().st_mode & 0o777 == (0o777 if os.name=="nt" else 0o751)
        call(PACK, "unpack", archive, root / "invalid", "/", success=False)
        call(PACK, "unpack", archive, str(out)+"/", success=False)
        assert not (root / "invalid").exists() and not list(root.glob(".shpack.*"))
    finally:
        for folder in root.glob("*/read-only"):
            folder.chmod(0o700)


def composites(root):
    src = root / "panels"
    src.mkdir()
    rng = random.Random(32)
    a, b = (Image.frombytes("RGB", (96, 96), rng.randbytes(96*96*3)) for _ in range(2))
    top, bottom = Image.new("RGB", (192, 96)), Image.new("RGB", (192, 96))
    top.paste(a)
    top.paste(b, (96, 0))
    bottom.paste(b)
    bottom.paste(a, (96, 0))
    full = Image.new("RGB", (192, 192))
    full.paste(top)
    full.paste(bottom, (0, 96))
    for name, image in zip("abcde", (a, b, top, bottom, full)):
        image.save(src / (name+".bmp"))
    for flag in ("--no-dict", "--dict-only"):
        path = root / (flag+".shpack")
        call(PACK, "pack", "--force-shc", "--cpu", "--jobs", "4", flag, path, src)
        rows = entries(path)
        assert rows[-1]["depth"] >= 2
        if flag == "--no-dict":
            assert [r["parents"] for r in rows[2:]] == [[0, 1], [0, 1], [2, 3]]
        # Cold selective extraction and warm full extraction exercise both
        # sides of the cache. No unselected dependencies may be written.
        out = root / flag
        call(PACK, "unpack", path, out, "e.bmp")
        assert digest(out) == {"e.bmp": digest(src)["e.bmp"]}
        call(PACK, "unpack", path, root / (flag+"-all"))
        assert digest(root / (flag+"-all")) == digest(src)


def dependency_budget(root):
    # Each BMP reserves just over 137.5 MiB. Its decoded RGB parent takes
    # another 0.75 MiB. Both images fit separately under either budget.
    src = root / "similar"
    src.mkdir()
    image = Image.frombytes("RGB", (512, 512), bytes(range(256))*3072)
    for name in ("a", "b"):
        image.putpixel((0, 0), (ord(name), 5, 3))
        image.save(src / (name + ".bmp"))
    ref = digest(src)
    fast = root / "plain.shpack"
    call(PACK, "pack", "--fast", fast, src)
    for mib in (138, 139):
        with patch.dict(os.environ, SHC_MEMORY_BUDGET_MIB=str(mib)):
            archive = root / f"parent-{mib}.shpack"
            call(PACK, "pack", "--cpu", "--jobs", "2", "--force-shc", "--codec", "speed", archive, src)
            call(PACK, "verify", archive)
            first, second = entries(archive)
            assert first["kind"] == "SHC-SPD1", first
            if mib == 138:
                assert second["kind"] == "SHC-SPD1", second
            else:
                assert second["parents"] == [0], second
            child = root / f"child-{mib}"
            call(PACK, "unpack", archive, child, "b.bmp")
            assert digest(child) == {"b.bmp": ref["b.bmp"]}
            if mib == 138:
                # Optimization of ordinary file entries also calls Writer.picture.
                optimized = root / "budget-opt.shpack"
                call(PACK, "optimize", "--cpu", fast, optimized)
                out = root / "budget-opt"
                call(PACK, "unpack", optimized, out)
                assert digest(out) == ref


def maximum(root):
    # The two inputs favor different CPU codecs. Enabling Metal must still
    # allow both of them to compete while there is time for more trials.
    n = 256
    green = random.Random(123).randbytes(n*n)
    red = green[n+1:] + green[:n+1]
    shifted = Image.frombytes("RGB", (n, n), b"".join(map(bytes, zip(red, green, green))))
    raw = bytes(c//2+64 for c in random.Random(123).randbytes(3*n*n))
    jpeg = io.BytesIO()
    Image.frombytes("RGB", (n, n), raw).save(jpeg, "JPEG", quality=60, subsampling=0)
    with Image.open(jpeg) as decoded:
        for name, image in (("shifted", shifted), ("photo", decoded)):
            bmp = root / (name+".bmp")
            image.save(bmp)
            sizes = []
            for mode in ("speed", "fusion"):
                stream = root / (name+mode+".shc")
                call(SHC, "pack", mode, bmp, stream)
                sizes.append(stream.stat().st_size)
            path = root / (name+".shpack")
            call(PACK, "pack", "--max", "--budget", "30", path, bmp)
            item, = entries(path)
            assert item["stored"] <= min(sizes), (item, sizes)
            call(PACK, "unpack", path, root / name)
            assert (root / name / bmp.name).read_bytes() == bmp.read_bytes()


def legacy_alias(root):
    # A valid old writer stored two independent copies before aliasing the
    # second. Rewriting that target as another alias would break the index.
    image = io.BytesIO()
    Image.new("RGB", (16, 16), (12, 34, 56)).save(image, "BMP")
    data = image.getvalue()
    sha = hashlib.sha256(data).digest()
    block = struct.pack("<II", len(data), len(data)) + sha
    index = struct.pack("<I", 2) + block*2 + struct.pack("<I", 3)
    for i, name in enumerate((b"a.bmp", b"b.bmp", b"c.bmp")):
        index += struct.pack("<I", len(name)) + name
        index += struct.pack("<IIQ", 2 if i == 2 else 1, 0o644, len(data)) + sha
        index += struct.pack("<II", 1, i if i < 2 else 0)
    if os.name=="nt":
        from test_windows_archive import index_tail
        tail = index_tail(index)
    else:
        z = subprocess.check_output(["zstd", "-qc", f"--stream-size={len(index)}"], input=index)
        tail = z + struct.pack("<QQ", len(z), len(index)) + hashlib.sha256(z).digest() + b"SHEND1\r\n"
    old, new = root / "old.shpack", root / "new.shpack"
    old.write_bytes(b"SHPACK1\n" + data*2 + tail)
    call(PACK, "verify", old)
    call(PACK, "optimize", "--cpu", old, new)
    assert new.stat().st_size <= old.stat().st_size
    call(PACK, "unpack", new, root / "aliases")
    assert digest(root / "aliases") == {name+".bmp": sha.hex() for name in "abc"}


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="mica-archive-") as tmp:
        for test in (directories, composites, dependency_budget, maximum, legacy_alias):
            test(Path(tmp))
            print("PASS", test.__name__)
