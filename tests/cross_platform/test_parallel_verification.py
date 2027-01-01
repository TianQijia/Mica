"""Exercise GSA verification on complete, split and shared image members."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
from struct import unpack_from
import subprocess
from tempfile import TemporaryDirectory

from viewer_fixtures import create


def tree(root):
    def digest(path):
        h = sha256()
        with path.open("rb") as stream:
            for block in iter(lambda: stream.read(1 << 20), b""):
                h.update(block)
        return h.hexdigest()

    return {p.relative_to(root).as_posix(): digest(p) if p.is_file() else None
            for p in root.rglob("*")}


def wrong_member(packet, name, expected):
    # Keep the payload, all batch hashes and the index checksum valid.
    data = bytearray(packet)
    start = len(data) - 48 - unpack_from("<Q", data, -48)[0]
    count = unpack_from("<I", data, start)[0]
    pos = start + 4 + count * 44
    files = unpack_from("<I", data, pos)[0]
    pos += 4
    for _ in range(files):
        size = unpack_from("<I", data, pos)[0]
        path = data[pos+4:pos+4+size].decode("utf-8")
        pos += 4 + size + 16  # type, permissions and original length
        if path == name:
            assert data[pos:pos+32].hex() == expected
            data[pos] ^= 1
            data[-40:-8] = sha256(data[start:-48]).digest()
            return data
        pos += 32
    raise AssertionError("Missing fixture member " + name)


def exercise(cli, backend, root):
    source = create(root)
    small = source / "small"
    small.mkdir()
    # Distinct contents and lengths. The whole directory fits in one ordinary
    # batch, followed by a file crossing the 32 MiB wire limit.
    for i in range(1024):
        (small / f"{i:04}.dat").write_bytes((f"record-{i:04}\n".encode() * 96)[:i+1])
    split = "z-split.dat"
    with (source / split).open("wb") as stream:
        for i in range(33):
            stream.write(bytes([i]) * (1 << 20))
    expected = tree(source)
    archive = root / "mixed.gsa"
    preferred = None if backend == "cpu" else "gpu"

    def invoke(op, *args, policy=preferred, fail=False):
        env = dict(os.environ, MICA_GPU=backend, MICA_VERIFY_STATS="1", SHPACK_PROGRESS="1")
        env.pop("MICA_VERIFY_BACKEND", None)
        if policy:
            env["MICA_VERIFY_BACKEND"] = policy
        result = subprocess.run([cli, op, "--backend", backend, "--jobs", "4", *args],
                                env=env, capture_output=True, timeout=120)
        log = result.stderr.decode("utf-8")
        assert result.returncode == int(fail), (op, args, result.returncode, log[-1400:])
        lines = log.splitlines()
        progress = [line.split("\t") for line in lines if line.startswith("SHP_PROGRESS\t")]
        assert progress and all(len(row) == 6 for row in progress), log[-1400:]
        values = [int(row[1]) for row in progress]
        assert values == sorted(values) and values.count(100) == int(not fail), values
        if fail:
            return
        reports = [line for line in lines if line.startswith("MICA_VERIFY_STATS ")]
        assert len(reports) == 1, log[-1400:]
        stats = {k: int(v) for k, v in (field.split("=") for field in reports[0].split()[1:])}
        assert 0 <= stats["verify_us"] <= stats["wall_us"], stats
        assert stats["overlap_starts"] >= 0, stats  # scheduling is timing-dependent
        if policy == "cpu" or backend == "cpu":
            assert stats["gpu_verify_bytes"] == 0 and stats["cpu_verify_bytes"] > 0, stats
        if backend == "cpu":
            assert stats["gpu_tasks"] == 0 and stats["cpu_tasks"] > 0, stats
        print(backend, policy or "default", op, reports[0], flush=True)
        return stats

    def check_full(stats):
        # Split original bytes must still reach streaming CPU verification.
        assert stats["cpu_tasks"] > 0 and stats["cpu_verify_bytes"] >= (33 << 20), stats
        if preferred == "gpu":
            # GPU image decoding alone cannot satisfy the verification check.
            assert stats["gpu_tasks"] > 0 and stats["sha_gpu_bytes"] >= sum(range(1, 1025)), stats
            assert stats["sha_gpu_messages"] >= 1024 and stats["sha_gpu_batches"] > 0, stats

    check_full(invoke("pack", archive, source))
    check_full(invoke("verify", archive))
    # Selecting just ordinary members must avoid a cold GPU setup, even
    # when other parts of the archive contain native device images.
    only = root / "only-ordinary"
    host = invoke("unpack", archive, only, "small", policy="auto")
    assert host["sha_gpu_batches"] == host["device_peak"] == host["gpu_tasks"] == 0, host
    assert tree(only / "small") == tree(small)
    invoke("verify", archive, policy="cpu")
    full = root / "full"
    check_full(invoke("unpack", archive, full))
    assert tree(full) == expected
    subset = root / "selected"
    invoke("unpack", archive, subset, "docs", "docs/a.txt", split, "images/a.png", policy="cpu")
    assert tree(subset) == {name: digest for name, digest in expected.items()
                            if name.startswith("docs/") or name in {"docs", split, "images", "images/a.png"}}

    packet = archive.read_bytes()
    bad = root / "damaged.gsa"
    blocked = root / "must-not-exist"

    def reject(*members, policy=preferred):
        before = set(root.iterdir())
        invoke("unpack", bad, blocked, *members, policy=policy, fail=True)
        assert not blocked.exists() and set(root.iterdir()) == before, "Partial output or leaked stage"

    # A changed batch is rejected even for a selective read of one member.
    altered = bytearray(packet)
    altered[8] ^= 1
    bad.write_bytes(altered)
    invoke("verify", bad, fail=True)
    reject("docs/a.txt")
    for name in ("small/1023.dat", split, "images/b.png"):
        bad.write_bytes(wrong_member(packet, name, expected[name]))
        listing = json.loads(subprocess.check_output([cli, "list", "--json", bad], timeout=30))
        assert next(e["sha256"] for e in listing["entries"] if e["path"] == name) != expected[name]
        invoke("verify", bad, fail=True)
        reject(name)
        reject("docs", "images/a.png", name)
        if name.startswith("small/"):
            reject()
            reject(name, policy="cpu")
    # The other PNG shares a GPB1 batch. A bad declared hash for its neighbour
    # must not be treated as corruption of the requested, independently checked file.
    good = root / "unaffected"
    invoke("unpack", bad, good, "images/a.png")
    assert tree(good) == {"images": None, "images/a.png": expected["images/a.png"]}
    print("PASS", backend, "1024 small originals, 33 MiB split, mixed images, selective SHA and rollback")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mica", type=Path)
    parser.add_argument("--backend", choices=("cpu", "cuda", "metal"), default="cpu")
    args = parser.parse_args()
    with TemporaryDirectory(prefix="mica-parallel-") as tmp:
        exercise(args.mica.resolve(strict=True), args.backend, Path(tmp))
