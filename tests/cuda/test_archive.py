"""GSA1 integration tests for native GPU builds, using only the standard library."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import random
import re
import stat
from struct import pack, unpack_from
import subprocess
import tempfile
from zlib import crc32

from backend import BUDGET, DEVICE, METAL, PACK

MAGIC = b"GSA1\r\n\x1a\n"
TRAILER = b"GSAEND1\n"
BATCH = 32 << 20


def run(*args, ok=True, device=DEVICE, budget=None):
    env = {**os.environ, "MICA_GPU": device, "SHPACK_PROGRESS": "1"}
    if budget is not None:
        env[BUDGET] = str(budget)
    cmd = [str(a).removeprefix("\\\\?\\") for a in args]
    p = subprocess.run([cli, *cmd], capture_output=True, env=env, timeout=240)
    assert p.returncode == (0 if ok else 1), (cmd, p.returncode, p.stderr.decode())
    events = [line.split("\t") for line in p.stderr.decode().splitlines()
              if line.startswith("SHP_PROGRESS\t")]
    if events:
        values = [int(row[1]) for row in events]
        assert all(len(row) == 6 and int(row[2]) <= int(row[3]) for row in events)
        assert values[0] == 0 and values == sorted(values)
        assert (100 in values) == ok
    elif ok and args[0] not in {"info", "list"}:
        raise AssertionError("missing progress")
    return p.stdout.decode()


def ordinary_batches(summary,total):
    # New ordinary records are CPU blocks; GPU budget no longer limits
    # their size. Host admission can choose smaller batches, but never
    # exceed the 32 MiB wire cap.
    assert "CPU-only" in summary and "0 / 0 B" in summary,summary
    return (total+BATCH-1)//BATCH


def digest(data):
    return sha256(data).digest()


def entry(name, size=0, sha=digest(b""), kind=1, mode=0o644):
    path = name.encode("utf8") if isinstance(name, str) else name
    return pack("<I", len(path)) + path + pack("<IIQ", kind, mode, size) + sha


def index_tail(records, entries):
    data = pack("<I", len(records)) + b"".join(records)
    data += pack("<I", len(entries)) + b"".join(entries)
    return data + pack("<Q", len(data)) + digest(data) + TRAILER


def record(raw, wire, kind=0):
    return pack("<III", kind, raw, len(wire)) + digest(wire)


def plain(data):
    # Noncanonical all-raw GSC1 bytes with correct checksums, independent of
    # the GPU encoder. Zero input makes a valid, sparse >4 GiB test possible.
    chunks = [b"\0" + data[i:i + 16384] for i in range(0, len(data), 16384)]
    offsets = [0]
    for chunk in chunks:
        offsets.append(offsets[-1] + len(chunk))
    head = pack("<11I", 0x31435347, 0, len(data), 0, 0, 0, 0, len(chunks), 0,
                offsets[-1], crc32(data)) + pack(f"<{len(offsets)}I", *offsets)
    wire = head + b"".join(chunks)
    return wire + pack("<I", crc32(wire))


def check_tree(root, files, directories):
    actual = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
    folders = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_dir()}
    assert actual == set(files), (actual, set(files))
    assert folders == set(directories)
    for name, value in files.items():
        restored = (root / name).read_bytes()
        assert len(restored) == len(value) and digest(restored) == digest(value), name


def roundtrip(root):
    src = root / "测试 🦊"
    deep = src.joinpath(*(str(i) + "长" * (43 if METAL else 52) for i in range(6)))
    deep.mkdir(parents=True)
    (src / "空目录").mkdir()
    (src / ".DS_Store").touch()
    (deep / ".ds_store").write_bytes(b"ignored")
    note = deep / "文 件 🦊.dat"
    name = note.relative_to(src).as_posix()
    assert len(str(note)) > 260
    files = {"empty": b"", name: bytes(range(256)) * (BATCH // 256 + 1) + b"\0\x1a"}
    rng = random.Random(114)
    files.update({f"small-{i:03d}.dat": rng.randbytes(i * 2) for i in range(80)})
    for key, data in files.items():
        (src / key).write_bytes(data)
    note.chmod(stat.S_IREAD)
    folders = {p.relative_to(src).as_posix() for p in src.rglob("*") if p.is_dir()}
    archive, output = root / "归档.shpack", root / "还原"
    summary = run("pack", PACK, "--jobs", "8", "--progress", archive, src)
    run("verify", "--jobs", "2", archive)
    # Exercise both directions between a default and a constrained device.
    run("verify", archive, budget=1024)
    compact = root / "compact.gsa"
    limited = run("pack", PACK, compact, src, budget=1024)
    limited_info = json.loads(run("info", compact))
    assert limited_info["blocks"] >= ordinary_batches(limited, limited_info["original"])
    assert limited_info["blocks"] >= 2
    run("verify", compact)
    original = archive.read_bytes()
    assert original.startswith(MAGIC)
    data = json.loads(run("info", archive, device="cpu"))
    assert data["format"] == "GSA1" and data["packed"] == len(original)
    assert data["original"] == sum(map(len, files.values()))
    assert data["blocks"] >= ordinary_batches(summary, data["original"])
    header, *rows = run("list", "--tsv", archive, device="cpu").splitlines()
    assert list(map(int, header.split("\t"))) == [data["original"], len(original), len(data["entries"])]
    assert len(rows) == len(data["entries"]) == len(folders) + len(files)
    for row, info in zip(rows, data["entries"]):
        assert row.split("\t") == [str(info["size"]), str(info["stored"]), info["kind"],
                                  info.get("codec", ""), "0", "0", "0", info["path"]]
        if info["kind"] != "dir":
            assert info["sha256"] == sha256(files[info["path"]]).hexdigest()
    run("unpack", "--jobs", "8", archive, str(output) + "///")
    check_tree(output, files, folders)
    assert readonly(output / name)
    selected = root / "selected"
    run("unpack", archive, selected, str(Path(name)))
    check_tree(selected, {name: files[name]}, folders - {"空目录"})
    run("unpack", archive, root / "partial", "空目录/")
    check_tree(root / "partial", {}, {"空目录"})
    run("unpack", archive, root / "empty", "empty")
    check_tree(root / "empty", {"empty": b""}, {})
    second = root / "second.shpack"
    run("pack", "--jobs", "1", PACK, second, src)
    assert second.read_bytes() == original
    run("pack", PACK, archive, src, ok=False)
    run("unpack", archive, output, ok=False)
    assert archive.read_bytes() == original
    run("unpack", archive, root / "bad", "missing", ok=False)
    for option in ("0", "9", "-1", "4x"):
        run("pack", PACK, "--jobs", option, root / "bad", src, ok=False)
    assert not (root / "bad").exists()
    index_size = unpack_from("<Q", original, len(original) - 48)[0]
    # A failed read-ahead task must discard a partially written large file.
    for offset in (8, len(original) - index_size - 49, len(original) - 1,
                   len(original) - 17, len(original) - 49):
        broken = root / "bad.shpack"
        broken.write_bytes(original[:offset] + bytes([original[offset] ^ 128]) + original[offset + 1:])
        run("unpack", broken, root / "bad", ok=False)
        assert not (root / "bad").exists()


def many_sources(root):
    a, b = root / "first", root / "second"
    a.mkdir()
    b.mkdir()
    (a / "inside").write_bytes(b"content")
    (b / "also").write_bytes(b"another")
    archive = root / "many.shpack"
    run("pack", PACK, archive, a, b, root / "second.shpack")
    run("unpack", archive, root / "many", "first/")
    check_tree(root / "many", {"first/inside": b"content"}, {"first"})
    run("unpack", archive, root / "inner", "second.shpack")
    assert (root / "inner/second.shpack").read_bytes() == (root / "second.shpack").read_bytes()
    empty = root / "no-files"
    empty.mkdir()
    run("pack", PACK, root / "empty.shpack", empty)
    run("verify", root / "empty.shpack")
    run("unpack", root / "empty.shpack", root / "none")
    check_tree(root / "none", {}, {})
    run("pack", PACK, root / "dups.shpack", a, a, ok=False)
    assert not (root / "dups.shpack").exists()


def readonly(path):
    if os.name != "nt":
        return not path.stat().st_mode & 0o222
    return bool(path.stat().st_file_attributes & stat.FILE_ATTRIBUTE_READONLY)


def publication(root):
    import ctypes

    source = root / "concurrent"
    folder = source / "read-only"
    folder.mkdir(parents=True)
    (folder / "note").write_bytes(b"staged bytes")
    if os.name != "nt":
        folder.chmod(0o555)
    else:
        assert ctypes.windll.kernel32.SetFileAttributesW(str(folder), stat.FILE_ATTRIBUTE_READONLY)
    destination = root / "published"
    archive = root / "race.shpack"
    try:
        procs = [subprocess.Popen([cli, "pack", PACK, archive, source],
                                  env={**os.environ, "MICA_GPU": DEVICE},
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
        for p in procs:
            p.communicate(timeout=60)
        assert sorted(p.returncode for p in procs) == [0, 1]
        # This publication race archive contains only CPU ordinary data.
        run("verify", archive, device="cpu")
        run("unpack", archive, destination, "read-only/note")
        parent = destination / "read-only"
        assert readonly(parent)
        assert (parent / "note").read_bytes() == b"staged bytes"
    finally:
        for p in (folder, destination / "read-only"):
            if p.exists():
                p.chmod(0o755 if os.name != "nt" else stat.S_IWRITE)


def malformed(root):
    archive = root / "invalid.shpack"
    target = root / "failed"
    bad = ("../outside", "a/../b", "./a", "/root", "a//b", "a/", "a\\b", "C:thing",
           "a\tb", "name.", "name ", "x|y", "a/" + "b" * 256, "CON", "NUL.txt", "COM¹",
           b"\xc0\x80", b"\xed\xa0\x80", b"a\0b")
    cases = [[entry(name)] for name in bad]
    cases += [[entry("a"), entry("A")], [entry("file"), entry("file/child")],
              [entry("absent/child")], [entry("x", 1)], [entry("x", kind=2)],
              [entry("x", mode=0o1777)], [entry("x", sha=bytes(32))],
              [entry("d", kind=0)], [entry("d", sha=bytes(32), kind=0), entry("D/n")]]
    if os.name != "nt":
        # Keep both POSIX writers portable to case-insensitive APFS.
        cases.append([entry("Café"), entry("CAFE\u0301")])
    for entries in cases:
        archive.write_bytes(MAGIC + index_tail([], entries))
        run("info", archive, ok=False)
    assert not (root / "outside").exists()
    raw = b"independent byte vector"
    wire = plain(raw)
    valid = [entry("file", len(raw), digest(raw))]
    archive.write_bytes(MAGIC + wire + index_tail([record(len(raw), wire)], valid))
    run("verify", archive)
    wrong = [entry("file", len(raw), digest(b"other"))]
    crc_bad = wire[:-1] + bytes([wire[-1] ^ 1])
    for stream, records, entries in (
            (wire, [record(len(raw), wire)], wrong),
            (wire, [record(len(raw), wire, kind=7)], valid),
            (wire, [record(1, wire)], valid),
            (crc_bad, [record(len(raw), crc_bad)], valid),
            (wire + b"!", [record(len(raw), wire)], valid)):
        archive.write_bytes(MAGIC + stream + index_tail(records, entries))
        run("unpack", archive, target, ok=False)
        assert not target.exists()


def high_offsets(root, verify):
    def sparse(f):
        if os.name != "nt":
            return True  # The POSIX test filesystem supports sparse writes.
        import ctypes
        import msvcrt
        handle = ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno()))
        returned = ctypes.c_ulong()
        return ctypes.windll.kernel32.DeviceIoControl(
            handle, 0x900C4, None, 0, None, 0, ctypes.byref(returned), None)

    path = root / "sparse.shpack"
    with path.open("wb") as f:
        if not sparse(f):
            print("SKIP: volume does not support sparse files")
            return
        zeros = bytes(BATCH)
        frame = plain(zeros)
        head = 48 + 4 * (BATCH // 16384)
        count = (1 << 32) // BATCH
        marker = b"data past 4 GiB"
        tail = plain(marker)
        h = sha256()
        f.write(MAGIC)
        for _ in range(count):
            f.write(frame[:head])
            f.seek(len(frame) - head - 4, 1)
            f.write(frame[-4:])
            h.update(zeros)
        f.write(tail)
        records = [record(BATCH, frame)] * count + [record(len(marker), tail)]
        entries = [entry("bulk", 1 << 32, h.digest()), entry("tail", len(marker), digest(marker))]
        f.write(index_tail(records, entries))
    data = json.loads(run("info", path))
    assert data["packed"] == path.stat().st_size > 1 << 32
    assert data["original"] == (1 << 32) + len(marker)
    run("unpack", path, root / "offset", "tail")
    check_tree(root / "offset", {"tail": marker}, {})
    if verify:
        run("verify", path)
        # Encode a real source that crosses a batch boundary and 4 GiB.
        # The sparse data are filled with zeros except for three markers.
        source = root / "large.bin"
        with source.open("wb") as f:
            assert sparse(f)
            for offset, text in ((BATCH - 2, b"cross batch"), ((1 << 32) - 1, b"cross 32"),
                                 ((1 << 32) + 379, b"end")):
                f.seek(offset)
                f.write(text)
        target = root / "large.gsa"
        summary = run("pack", PACK, target, source)
        metadata = json.loads(run("info", target))
        assert metadata["original"] == (1 << 32) + 382
        assert metadata["blocks"] >= ordinary_batches(summary, metadata["original"])
        h = sha256()
        with source.open("rb") as f:
            while block := f.read(8 << 20):
                h.update(block)
        assert metadata["entries"][0]["sha256"] == h.hexdigest()
        run("verify", target)
    print("Sparse logical size:", path.stat().st_size, "bytes, complete verify:", verify)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shpack", type=Path)
    parser.add_argument("--work", type=Path)
    parser.add_argument("--large", action="store_true", help="also verify all 4 GiB of sparse data")
    args = parser.parse_args()
    cli = args.shpack.resolve(strict=True)
    # Supply the extended prefix to TemporaryDirectory itself. Its cleanup
    # routine then handles the deliberately long names on older Windows too.
    work = (args.work or Path(tempfile.gettempdir())).resolve()
    base = str(work)
    if os.name == "nt" and not base.startswith("\\\\?\\"):
        base = "\\\\?\\UNC\\" + base[2:] if base.startswith("\\\\") else "\\\\?\\" + base
    with tempfile.TemporaryDirectory(prefix="gsa-", dir=base) as temp:
        folder = Path(temp)
        roundtrip(folder)
        many_sources(folder)
        publication(folder)
        malformed(folder)
        high_offsets(folder, args.large)
        assert not list(folder.rglob(".shpack.*"))
    print("PASS GSA1 batching, structure, file and directory restoration, checksums and publication")
