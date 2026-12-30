"""Windows filesystem and SHPACK1 interoperability checks, no Python packages.

Pass --gpu nvidia --gpu intel to exercise both devices when available.
Use --reader path/to/another/shpack.exe to check the other architecture.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import re
import stat
import struct
import subprocess
import tempfile


def run(*args, success=True, progress=False, device="cpu", exe=None, budget=None):
    env = {**os.environ, "SHPACK_PROGRESS": str(int(progress)), "MICA_GPU": device}
    if budget is not None:
        env["SHC_MEMORY_BUDGET_MIB"] = str(budget)
    # Python needs extended paths when system-wide long paths are off. The
    # actual command line should still accept ordinary shell paths.
    args = [str(a).removeprefix("\\\\?\\") for a in args]
    proc = subprocess.run([exe or pack, *args], env=env, capture_output=True)
    assert proc.returncode == (0 if success else 1), (args, proc.returncode, proc.stderr.decode())
    if progress:
        events = [row.split("\t") for row in proc.stderr.decode().splitlines()
                  if row.startswith("SHP_PROGRESS\t")]
        values = [int(row[1]) for row in events]
        assert all(len(row) == 6 and int(row[2]) <= int(row[3]) for row in events)
        assert values == sorted(values) and values[0] == 0
        assert (100 in values) == success
    return proc.stdout.decode()


def digest(data):
    return hashlib.sha256(data).digest()


def index_tail(index):
    # An independently constructed Zstandard single-segment frame with one
    # raw block. This verifies compatibility without depending on a zstd CLI.
    assert len(index) <= 128 * 1024
    frame = struct.pack("<IBI", 0xFD2FB528, 0xA0, len(index))
    frame += ((len(index) << 3) | 1).to_bytes(3, "little") + index
    return (frame + struct.pack("<QQ", len(frame), len(index))
            + digest(frame) + b"SHEND1\r\n")


def entry(name, size=0, sha=digest(b""), ids=()):
    name = name.encode("utf-8")
    return (struct.pack("<I", len(name)) + name + struct.pack("<IIQ", 1, 0o644, size)
            + sha + struct.pack("<I", len(ids)) + b"".join(struct.pack("<I", i) for i in ids))


def roundtrip(root):
    src = root / "测试 🦊"
    deep = src.joinpath(*[str(i) + "长" * 64 for i in range(5)])
    deep.mkdir(parents=True)
    (src / "空目录").mkdir()
    (src / ".DS_Store").write_bytes(b"skip")
    (src / "empty").touch()
    data = bytes(range(256)) * 8193 + b"\x1a\0\r\n"
    note = deep / "文 件🦊.dat"
    assert len(str(note)) > 260
    note.write_bytes(data)
    note.chmod(stat.S_IREAD)
    (src / "copy").write_bytes(data)
    name = note.relative_to(src).as_posix()
    archive = root / "原包.shpack"
    run("pack", "--fast", archive, src, progress=True)
    run("verify", archive, progress=True)
    info = json.loads(run("info", archive))
    assert info["original"] == 2 * len(data) and info["packed"] == archive.stat().st_size
    files = {e["path"]: e["sha256"] for e in info["entries"] if e["kind"] != "dir"}
    assert files == {name: digest(data).hex(), "copy": digest(data).hex(), "empty": digest(b"").hex()}
    assert any(e["kind"] == "alias" for e in info["entries"])
    header, *rows = run("list", "--tsv", archive).splitlines()
    assert list(map(int, header.split("\t"))) == [info["original"], info["packed"], len(info["entries"])]
    assert len(rows) == len(info["entries"])
    for row, e in zip(rows, info["entries"]):
        assert row.split("\t") == [str(e["size"]), str(e["stored"]), e["kind"],
                                   "", "0", "0", "0", e["path"]]

    new = root / "优化.shpack"
    run("optimize", archive, new, progress=True)
    assert new.stat().st_size <= archive.stat().st_size
    out = root / "已还原"
    run("unpack", new, str(out) + "///", progress=True)
    assert (out / "空目录").is_dir() and (out / "empty").read_bytes() == b""
    assert (out / name).read_bytes() == (out / "copy").read_bytes() == data
    assert (out / name).stat().st_file_attributes & stat.FILE_ATTRIBUTE_READONLY
    assert not (out / "copy").stat().st_file_attributes & stat.FILE_ATTRIBUTE_READONLY
    selected = root / "单项"
    run("unpack", archive, selected, str(Path(name)))
    assert (selected / name).read_bytes() == data and not (selected / "copy").exists()
    # Long absolute input and output arguments, as well as long members.
    nested = deep / "另一个包.shpack"
    run("pack", "--fast", nested, note)
    run("verify", nested)

    before = archive.read_bytes()
    run("pack", archive, src, success=False)
    run("optimize", new, archive, success=False)
    run("unpack", new, out, success=False)
    assert archive.read_bytes() == before and (out / name).read_bytes() == data
    damaged = root / "损坏.shpack"
    damaged.write_bytes(before[:8] + bytes([before[8] ^ 1]) + before[9:])
    failed = root / "未完成"
    run("unpack", damaged, failed, success=False, progress=True)
    run("optimize", damaged, failed, success=False)
    run("pack", "--codec", "gpufit", "--cpu", failed, note, success=False)
    run("pack", "--gpu", failed, note, success=False)
    assert not failed.exists()

    # No-gain optimization copies the original verbatim through the same
    # handle, including the footer. A second writer cannot replace it.
    tiny = root / "tiny.shpack"
    writers = [subprocess.Popen([pack, "pack", "--fast", tiny, src / "empty"],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
    results = [writer.communicate() for writer in writers]
    assert sorted(p.returncode for p in writers) == [0, 1], [(o.decode(), e.decode()) for o, e in results]
    same = root / "same.shpack"
    run("optimize", tiny, same)
    assert same.read_bytes() == tiny.read_bytes()


def incompatible_names(root):
    # These Mac names can be listed and checked. Windows extraction must
    # never normalize, truncate, merge, or publish a partial directory.
    archive = root / "names.shpack"
    out = root / "names"
    names = ["con.txt", "LPT²", "a.", "trailing ", "foo*bar", "AUX .txt", "CONOUT$"]
    if (root / "TINY.SHPACK").exists():
        names.append("OK")
    for name in names:
        index = struct.pack("<II", 0, 2) + entry("ok") + entry(name)
        archive.write_bytes(b"SHPACK1\n" + index_tail(index))
        run("verify", archive)
        run("unpack", archive, out, success=False)
        assert not out.exists()
    run("unpack", archive, out, "ok")
    assert list(out.iterdir()) == [out / "ok"]


def links(root):
    # Creating a junction does not require Windows Developer Mode.
    src = root / "links"
    src.mkdir()
    link = src / "link"
    try:
        link.symlink_to(root / "names", target_is_directory=True)
    except OSError as err:
        if err.winerror != 1314:
            raise
        subprocess.run([os.environ["COMSPEC"], "/D", "/C", "mklink", "/J", "link", r"..\names"],
                       cwd=str(src).removeprefix("\\\\?\\"), check=True, capture_output=True)
    assert (link / "ok").is_file()
    target = root / "links.shpack"
    run("pack", "--fast", target, src, success=False)
    run("pack", "--fast", target, link / "ok", success=False)
    run("unpack", root / "tiny.shpack", link / "out", success=False)
    assert not target.exists() and not (link / "out").exists()


def high_offsets(root):
    # The x86 reader must seek past 4 GiB, even though size_t is only 32 bits.
    # A sparse source keeps the test small on disk. Read only the last entry.
    import ctypes
    import msvcrt

    archive = root / "sparse.shpack"
    with archive.open("wb") as stream:
        handle = ctypes.c_void_p(msvcrt.get_osfhandle(stream.fileno()))
        returned = ctypes.c_ulong()
        if not ctypes.windll.kernel32.DeviceIoControl(
                handle, 0x900C4, None, 0, None, 0, ctypes.byref(returned), None):  # FSCTL_SET_SPARSE
            print("SKIP sparse file unsupported on this volume")
            return
        block = bytes(2 * 1024 * 1024)
        sha = hashlib.sha256()
        for _ in range(64):
            sha.update(block)
        marker = b"past 4 GiB"
        index = struct.pack("<I", 2049)
        index += (struct.pack("<II", len(block), len(block)) + digest(block)) * 2048
        index += struct.pack("<II", len(marker), len(marker)) + digest(marker)
        index += struct.pack("<I", 33)
        for i in range(32):
            index += entry(f"bulk{i}", len(block) * 64, sha.digest(), range(i * 64, (i + 1) * 64))
        index += entry("tail", len(marker), digest(marker), (2048,))
        stream.write(b"SHPACK1\n")
        stream.seek((1 << 32) + 8)
        stream.write(marker + index_tail(index))
    info = json.loads(run("info", archive))
    assert info["packed"] == archive.stat().st_size and info["original"] == (1 << 32) + len(marker)
    run("unpack", archive, root / "offset", "tail")
    assert (root / "offset" / "tail").read_bytes() == marker


def bitmap(width, height, pixels):
    # Uncompressed bottom-up 24-bit BMP, row size divisible by four.
    return (struct.pack("<2sI4xI", b"BM", 54 + len(pixels), 54)
            + struct.pack("<IiiHH24x", 40, width, height, 1, 24) + pixels)


def memory_budget(root):
    source = root / "预算.bmp"
    source.write_bytes(bitmap(384, 256, bytes(384 * 256 * 3)))
    raw = root / "raw.shpack"
    # Enough room for the source file alone, insufficient room for the pixels.
    report = run("pack", "--force-shc", raw, source, budget=130)
    assert "内存" in report
    item, = json.loads(run("info", raw))["entries"]
    assert item["kind"] in ("zstd", "store")
    retained = root / "retained.shpack"
    run("optimize", raw, retained, budget=128)
    run("unpack", retained, root / "raw", budget=128)
    assert (root / "raw" / source.name).read_bytes() == source.read_bytes()
    coded = root / "coded.shpack"
    run("pack", "--force-shc", "--codec", "fusion", coded, source, budget=512)
    entry, = json.loads(run("info", coded, budget=128))["entries"]
    assert entry["kind"] == "SHC-FUS1"
    run("unpack", coded, root / "low", budget=128, success=False)
    assert not (root / "low").exists()


def path_edges(root):
    work = root / "驱动相对"
    work.mkdir()
    sample = work / "demo.txt"
    sample.write_bytes(b"drive-relative ok")
    plain_work = str(work).removeprefix("\\\\?\\")
    drive = plain_work[:2].lower()
    env = {**os.environ, "SHPACK_PROGRESS": "0", "MICA_GPU": "cpu"}
    proc = subprocess.run([pack, "pack", "--fast", f"{drive}rel.shpack", f"{drive}demo.txt"],
                          cwd=plain_work, env=env, capture_output=True)
    assert proc.returncode == 0, proc.stderr.decode()
    archive = work / "rel.shpack"
    assert archive.is_file()
    proc = subprocess.run([pack, "unpack", f"{drive}rel.shpack", f"{drive}out"],
                          cwd=plain_work, env=env, capture_output=True)
    assert proc.returncode == 0, proc.stderr.decode()
    assert (work / "out" / "demo.txt").read_bytes() == b"drive-relative ok"
    # Trailing space on a drive-relative path must not be silently stripped.
    bad = subprocess.run([pack, "pack", "--fast", f"{drive}bad.shpack", f"{drive}demo "],
                         cwd=plain_work, env=env, capture_output=True)
    assert bad.returncode == 1 and not (work / "bad.shpack").exists()
    for invalid in ("\\\\?\\UNC\\", "\\\\?\\unc\\", "\\\\?\\unc\\server", "\\\\server",
                    "\\\\server\\", "\\\\server\\.", "\\\\server\\..", "\\\\.\\NUL", "\\\\?\\NUL"):
        res = subprocess.run([pack, "info", invalid], env=env, capture_output=True)
        assert res.returncode == 1 and "不支持设备路径" in res.stderr.decode(), (invalid, res.stderr.decode())
    # Redirecting stderr to NUL must not treat NUL as an interactive console.
    nul = subprocess.run([pack, "verify", str(archive).removeprefix("\\\\?\\")],
                         env=env, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    assert nul.returncode == 0


def gpu_archive(root, device, reader):
    devices = run("--devices", device=device)
    if not re.search(r"^\d+\s+.+ \[active\]$", devices, re.MULTILINE):
        print(f"SKIP MICA_GPU={device}, no matching active Direct3D adapter")
        return
    src = root / "图片"
    src.mkdir()
    width, height = 384, 256

    rng = random.Random(17)
    stride = width * 3
    left, right = (rng.randbytes(stride * height) for _ in range(2))
    both = bytearray(b"".join(left[i:i+stride] + right[i:i+stride] for i in range(0, len(left), stride)))
    both[10] ^= 1  # Exercise a nonzero GPU delta as well as exact copies.
    files = {"1.bmp": bitmap(width, height, left), "2.bmp": bitmap(width, height, right),
             "3.bmp": bitmap(2 * width, height, both), "说明.txt": ("测试 Zstd 0123456789" * 90000).encode()}
    for name, data in files.items():
        (src / name).write_bytes(data)
    archive = root / "images.shpack"
    report = run("pack", "--gpu", "--gpu-zstd", "--force-shc", "--codec", "gpufit",
                 archive, src, device=device)
    assert re.search(r"GPU 试压 [1-9]\d* 块", report), report
    assert re.search(r"训练 [1-9]\d* 次", report), report
    assert re.search(r"跨图差值 [1-9]\d* 次", report), report
    info = json.loads(run("info", archive, exe=reader))
    kinds = [item["kind"] for item in info["entries"]]
    assert kinds.count("SHC-MGD1") == 2 and ("layers" in kinds or "tiles" in kinds), info
    run("verify", archive, exe=reader)
    out = root / "恢复"
    run("unpack", archive, out, exe=reader)
    assert {p.name: p.read_bytes() for p in out.iterdir()} == files
    optimized = root / "optimized.shpack"
    run("optimize", "--cpu", archive, optimized, exe=reader)
    assert optimized.stat().st_size <= archive.stat().st_size
    run("verify", optimized)
    print(f"PASS MICA_GPU={device} MGD1, GPU delta and Zstd, CPU restoration and optimization")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pack", type=Path)
    parser.add_argument("--reader", type=Path)
    parser.add_argument("--gpu", action="append", default=[])
    args = parser.parse_args()
    pack = args.pack.resolve()
    build = Path(__file__).resolve().parents[3] / "build"
    with tempfile.TemporaryDirectory(prefix="archive-", dir="\\\\?\\" + str(build)) as tmp:
        folder = Path(tmp)
        roundtrip(folder)
        incompatible_names(folder)
        links(folder)
        high_offsets(folder)
        memory_budget(folder)
        path_edges(folder)
        leftover = list(folder.rglob(".shpack.*"))
        assert not leftover, leftover
        for index, gpu in enumerate(args.gpu):
            work = folder / f"gpu{index}"
            work.mkdir()
            gpu_archive(work, gpu, args.reader)
    print("PASS Windows paths, read-only files, SHA-256, TSV, progress, rollback and publication")
