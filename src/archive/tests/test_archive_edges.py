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


def cross_second_pass(root):
    # Distinct but related lossless canvases are encoded independently first.
    # Cross-picture references, if profitable, are added to a separate output.
    src = root / "cross-pass"
    src.mkdir()
    rng = random.Random(812)
    a = Image.frombytes("RGB", (192, 192), rng.randbytes(192*192*3))
    b = Image.frombytes("RGB", (192, 192), rng.randbytes(192*192*3))
    panel = Image.new("RGB", (384, 192))
    panel.paste(a, (0,0)); panel.paste(b, (192,0))
    for name, image in (("a",a),("b",b),("panel",panel)):
        image.save(src / (name+".bmp"))
    first = root / "cross-first.shpack"
    final = root / "cross-final.shpack"
    call(PACK, "pack", "--cpu", "--independent", "--force-shc", "--codec", "speed", first, src)
    before = first.read_bytes()
    assert not any(row["parents"] for row in entries(first))
    call(PACK, "optimize", "--cross-image", "--cpu", "--jobs", "4", first, final)
    assert first.read_bytes()==before and final.stat().st_size<first.stat().st_size
    assert any(row["parents"] for row in entries(final))
    out = root / "cross-restored"
    call(PACK, "unpack", "--jobs", "4", final, out)
    assert digest(out)==digest(src)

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



def queue_pressure(root):
    # Four 1024² 24-bit BMPs exceed the dependency queue estimate together.
    # An oversize item must still advance alone. Mix directories and plain
    # entries into the scan so look-ahead and commit use the same credits.
    src = root / "pressure"
    src.mkdir()
    for i, side in enumerate((1024, 1024, 1024, 1024, 1872, 256)):
        Image.new("RGB", (side, side), (i*17, 50, 31)).save(src / f"{i}.bmp")
    (src / "3a.txt").write_bytes(b"plain")
    (src / "5a").mkdir()
    (src / "5a" / "alias.bmp").write_bytes((src / "0.bmp").read_bytes())
    archive = root / "pressure.shpack"
    for invalid in ("0", "9"):
        call(PACK, "pack", "--jobs", invalid, archive, src, success=False)
        assert not archive.exists()
    call(PACK, "pack", "--cpu", "--codec", "speed", "--jobs", "8", archive, src, meter=True)
    call(PACK, "verify", "--jobs", "2", archive)
    out = root / "pressure-out"
    call(PACK, "unpack", "--jobs", "4", archive, out)
    assert digest(out) == digest(src)


def parallel_independent(root):
    # Exercise real per-file coding workers, plain blocks and aliases in
    # one archive. A corrupt final block must not publish a partial tree.
    src = root / "parallel-source"
    src.mkdir()
    (src / "nested").mkdir()
    for i in range(12):
        w, h = 192+i*13, 144+i*7
        buf = bytes((x*3+y*5+i*17+c*11)&255
                    for y in range(h) for x in range(w) for c in range(3))
        Image.frombytes("RGB", (w, h), buf).save(src / "nested" / f"{i:02d}.bmp")
    for i in range(4):
        Image.new("RGBA", (191+i, 151+i), (i+1, 23, 45, 0)).save(src / f"alpha-{i}.png")
    Image.frombytes("RGB", (192, 160), random.Random(13).randbytes(192*160*3)).save(
        src / "ordinary.jpg", quality=82, subsampling=0)
    (src / "copy-image.bmp").write_bytes((src / "nested" / "00.bmp").read_bytes())
    data = random.Random(33).randbytes(2*1024*1024+37)
    (src / "data.bin").write_bytes(data)
    (src / "copy.bin").write_bytes(data)
    (src / "empty.txt").touch()
    ref = digest(src)
    archives = []
    for jobs in (1, 4):
        archive = root / f"parallel-{jobs}.shpack"
        archives.append(archive)
        call(PACK, "pack", "--cpu", "--force-shc", "--independent", "--codec", "speed",
             "--jobs", str(jobs), archive, src, meter=True)
        rows = entries(archive)
        assert sum(r["kind"]=="SHC-SPD1" for r in rows)>=12, rows
        assert any(r["kind"]=="alias" for r in rows), rows
        for read_jobs in (1, 4):
            out = root / f"parallel-{jobs}-{read_jobs}"
            call(PACK, "verify", "--jobs", str(read_jobs), archive, meter=True)
            call(PACK, "unpack", "--jobs", str(read_jobs), archive, out, meter=True)
            assert digest(out)==ref
    assert [r["kind"] for r in entries(archives[0])]==[r["kind"] for r in entries(archives[1])]
    # Non-forced mode compares SHC against the original's Zstd plan.
    # Moving that plan to reader workers must not change a single byte.
    normal = []
    for jobs in (1, 4):
        archive = root / f"parallel-normal-{jobs}.shpack"
        call(PACK, "pack", "--cpu", "--independent", "--codec", "speed",
             "--jobs", str(jobs), archive, src, meter=True)
        call(PACK, "verify", "--jobs", str(jobs), archive)
        out = root / f"parallel-normal-{jobs}"
        call(PACK, "unpack", "--jobs", str(jobs), archive, out)
        assert digest(out)==ref
        normal.append(archive.read_bytes())
    assert normal[0]==normal[1]
    auto = root / "parallel-balanced.shpack"
    call(PACK, "pack", "--cpu", "--independent", "--jobs", "4", auto, src)
    out = root / "parallel-balanced"
    call(PACK, "unpack", "--jobs", "4", auto, out)
    assert digest(out)==ref
    with patch.dict(os.environ, SHC_MEMORY_BUDGET_MIB="150"):
        call(PACK, "verify", "--jobs", "8", archives[1], meter=True)
        out = root / "parallel-low-memory"
        call(PACK, "unpack", "--jobs", "8", archives[1], out, meter=True)
        assert digest(out)==ref
    out = root / "parallel-selected"
    call(PACK, "unpack", "--jobs", "4", archives[1], out, "nested/03.bmp")
    assert digest(out)=={"nested/03.bmp":ref["nested/03.bmp"]}
    broken = root / "parallel-broken.shpack"
    raw = bytearray(archives[1].read_bytes())
    index_size, = struct.unpack_from("<Q", raw, len(raw)-56)
    raw[len(raw)-56-index_size-1] ^= 1
    broken.write_bytes(raw)
    call(PACK, "verify", "--jobs", "4", broken, success=False, meter=True)
    rejected = root / "parallel-rejected"
    call(PACK, "unpack", "--jobs", "4", broken, rejected, success=False, meter=True)
    assert not rejected.exists() and not list(root.glob(".shpack.*"))



def parallel_plain_blocks(root):
    # A single multi-block file must use separate Zstd workers while
    # preserving deduplication within/among files and the last short block.
    src = root / "block-source"
    src.mkdir()
    rng = random.Random(9001)
    pieces = [rng.randbytes(64*1024)*32 for _ in range(3)]
    data = (pieces[0]+pieces[1]+pieces[0]+pieces[2])*4+b"tail"
    (src / "a.bin").write_bytes(data)
    (src / "b.bin").write_bytes(pieces[1]+pieces[2]+pieces[2]+b"other")
    (src / "c.bin").write_bytes(data)
    ref = digest(src)
    archives = []
    for jobs in (1, 4, 8):
        archive = root / f"block-{jobs}.shpack"
        call(PACK, "pack", "--cpu", "--jobs", str(jobs), archive, src, meter=True)
        call(PACK, "verify", "--jobs", str(jobs), archive)
        out = root / f"block-{jobs}"
        call(PACK, "unpack", "--jobs", str(jobs), archive, out)
        assert digest(out)==ref
        archives.append(archive.read_bytes())
    assert archives[0]==archives[1]==archives[2]
    # Low budget chooses the serial route without changing the archive.
    with patch.dict(os.environ, SHC_MEMORY_BUDGET_MIB="40"):
        archive = root / "block-low-budget.shpack"
        call(PACK, "pack", "--cpu", "--jobs", "8", archive, src)
        assert archive.read_bytes()==archives[0]

def parallel_extended(root):
    # Palette PNG has no short RGB container recipe, so force-shc uses
    # IMG1 including transparency and the original-byte repair stream.
    src = root / "extended-source"
    src.mkdir()
    for i in range(4):
        image=Image.new("P",(65+i,49+i))
        image.putpalette([c for j in range(256) for c in (j,(j*3)%256,(j*5)%256)])
        image.putdata([(x+2*y+i)%16 for y in range(image.height) for x in range(image.width)])
        image.save(src / f"{i}.png", transparency=0)
    archives=[]
    for jobs in (1,4):
        archive=root / f"extended-{jobs}.shpack"
        call(PACK,"pack","--cpu","--force-shc","--independent","--codec","speed",
             "--jobs",str(jobs),archive,src)
        assert all(row["kind"]=="SHC-IMG1" for row in entries(archive)), entries(archive)
        out=root / f"extended-{jobs}"
        call(PACK,"verify","--jobs","4",archive)
        call(PACK,"unpack","--jobs","4",archive,out)
        assert digest(out)==digest(src)
        archives.append(archive.read_bytes())
    assert archives[0]==archives[1]

def fixed_lane_parallel(root):
    # PYF1's fixed eight lanes are not a configurable codec thread budget.
    # Exercise them on multiple independent files, including CPU-only hosts.
    src = root / "fixed-lane-source"
    src.mkdir()
    for i in range(3):
        w, h = 65+i*4, 49+i*3
        image = Image.new("RGB", (w, h))
        image.putdata([((x+i*4)%256, (y+i*13)%256, (x+y+i*7)%256)
                       for y in range(h) for x in range(w)])
        image.save(src / f"{i}.bmp")
    archive = root / "fixed-lanes.shpack"
    call(PACK, "pack", "--cpu", "--force-shc", "--independent", "--codec", "fastcpu",
         "--jobs", "1", archive, src)
    assert all(row["kind"]=="SHC-PYF1" for row in entries(archive))
    for jobs in (1, 4, 8):
        out = root / f"fixed-lanes-{jobs}"
        call(PACK, "verify", "--jobs", str(jobs), archive, meter=True)
        call(PACK, "unpack", "--jobs", str(jobs), archive, out, meter=True)
        assert digest(out)==digest(src)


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
        for test in (directories, composites, cross_second_pass, dependency_budget, maximum, queue_pressure, parallel_independent, parallel_plain_blocks, parallel_extended, fixed_lane_parallel, legacy_alias):
            test(Path(tmp))
            print("PASS", test.__name__)
