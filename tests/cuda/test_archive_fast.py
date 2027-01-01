"""Test the native GPU fast archive writer and the shared ordered reader."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

from backend import DEVICE, PACK


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def png(level):
    header = struct.pack(">2I5B", 512, 256, 8, 2, 0, 0, 0)
    rows = b"".join(b"\0" + bytes((i * 17 + y) & 255 for i in range(1536)) for y in range(256))
    stream = zlib.compress(rows, level)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"tEXt", b"Source\0Mica")
            + chunk(b"IDAT", stream[:1]) + chunk(b"IDAT", stream[1:]) + chunk(b"IEND", b""))


def run(*args, ok=True, reader=None, gpu=DEVICE):
    env = {**os.environ, "MICA_GPU": gpu, "SHPACK_PROGRESS": "1"}
    p = subprocess.run([reader or cli, *args], env=env, capture_output=True, timeout=90)
    assert p.returncode == (0 if ok else 1), (args, p.returncode, p.stderr.decode())
    events = [line.split("\t") for line in p.stderr.decode().splitlines() if line.startswith("SHP_PROGRESS\t")]
    if events:
        values = [int(row[1]) for row in events]
        assert all(len(row) == 6 and int(row[2]) <= int(row[3]) for row in events)
        assert values == sorted(values) and values[0] == 0 and (100 in values) == ok
    return p.stdout


def files(source):
    result = {}
    for path in source.rglob("*"):
        if path.is_file():
            with path.open("rb") as f:
                h = sha256()
                while block := f.read(1 << 20):
                    h.update(block)
            result[path.relative_to(source).as_posix()] = (path.stat().st_size, h.hexdigest())
    return result


def exercise(root, reader):
    src = root / "in"
    (src / "empty").mkdir(parents=True)
    (src / "parts").mkdir()
    # This file spans two batches. Its last bytes must follow the first
    # batch's writes even when the next input has already been decoded.
    with (src / "parts/跨批.bin").open("wb") as out:
        for i in range(33):
            out.write(bytes([(i * 17) & 255]) * (1 << 20))
        out.write(b"\x1aEND")
    (src / "byte").touch()
    for n in range(5):
        (src / f"tiny-{n}.png").write_bytes(png(6))
    (src / "stored.png").write_bytes(png(0))
    expected = files(src)
    assert (PACK+" [--fast|--cpu-jpeg]").encode() in run("--help")
    packets = []
    for jobs in (1, 2, 3, 5, 8):
        archive = root / f"new-{jobs}.gsa"
        run("pack", "--jobs", str(jobs), PACK, "--fast", "--progress", archive, src)
        info = json.loads(run("info", archive, gpu="cpu"))
        assert info["format"] == "GSA1" and info["blocks"] >= 3
        entries = [e for e in info["entries"] if e["kind"] != "dir"]
        assert {e["path"]: (e["size"], e["sha256"]) for e in entries} == expected
        assert any(e["path"] == "stored.png" and e["kind"] == "GSC1-PNG" for e in entries)
        packets.append(archive.read_bytes())
        destination = root / f"result-{jobs}"
        run("unpack", "--jobs", str(jobs), archive, destination)
        assert (destination / "empty").is_dir() and files(destination) == expected
    assert all(packet == packets[0] for packet in packets)
    selected = root / "selection"
    # New CPU block kinds need a new reader; old archives remain readable.
    run("unpack", archive, selected, "parts")
    assert files(selected) == {"parts/跨批.bin": expected["parts/跨批.bin"]}
    run("verify", archive)
    run("pack", PACK, root / "standard.gsa", src, reader=reader)
    run("unpack", "--jobs", "5", root / "standard.gsa", root / "old")
    assert files(root / "old") == expected
    # Different writer generations intentionally choose different wire kinds.
    run("pack", PACK, "--fast", archive, src, ok=False)
    assert archive.read_bytes() == packets[-1]
    for flags in ((PACK, "--fast", "--fast"), (PACK, "--fast", "--cpu"), (PACK, "--fast", "--jobs", "0")):
        run("pack", *flags, root / "wrong", src, ok=False)
    unavailable = "cuda" if DEVICE == "metal" else "metal"
    run("pack", "--backend", unavailable, "--fast", root / "wrong", src, gpu="cpu", ok=False)
    run("verify", PACK, "--fast", archive, ok=False)
    assert not (root / "wrong").exists()
    damaged = bytearray(packets[-1])
    index_size = struct.unpack_from("<Q", damaged, len(damaged) - 48)[0]
    damaged[-49 - index_size] ^= 1
    broken = root / "broken.gsa"
    broken.write_bytes(damaged)
    run("unpack", "--jobs", "5", broken, root / "unfinished", ok=False)
    assert not (root / "unfinished").exists() and not list(root.rglob(".shpack.*"))
    print("PASS GSA1 fast, parallel I/O, byte checks, standard reader, flags and rollback")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shpack", type=Path)
    parser.add_argument("--reader", type=Path, help="optional reference GSA1 reader/writer")
    parser.add_argument("--work", type=Path)
    args = parser.parse_args()
    cli = args.shpack.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="gsa-fast-", dir=args.work) as temp:
        exercise(Path(temp), args.reader.resolve(strict=True) if args.reader else None)
