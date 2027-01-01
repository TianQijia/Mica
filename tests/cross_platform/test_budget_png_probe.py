"""Check PNG fallback under a 256 MiB host or device budget."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import subprocess
import tempfile

from viewer_fixtures import original_png


def exercise(cli, backend, root):
    env = dict(os.environ, MICA_GPU=backend, MICA_METAL_MEMORY_MIB="256",
               MICA_CUDA_MEMORY_MIB="256", MICA_VERIFY_STATS="1")
    env.pop("MICA_VERIFY_BACKEND", None)
    if backend == "cpu":
        env["SHC_MEMORY_BUDGET_MIB"] = "256"

    def run(op, *args):
        out = subprocess.run([cli, op, "--backend", backend, "--jobs", "4", *args],
                             env=env, check=True, capture_output=True, encoding="utf-8")
        reports = [line for line in out.stderr.splitlines() if line.startswith("MICA_VERIFY_STATS ")]
        assert len(reports) == 1, (op, out.stderr[-1200:])
        stats = dict(pair.split("=", 1) for pair in reports[0].split()[1:])
        assert 0 <= int(stats["device_peak"]) <= 256 << 20, (op, stats)

    width = height = 1536
    size = width * height * 3
    noise = random.Random(301).randbytes(size)
    # A compressible start passes the prefix probe, but saves less than 1%
    # across the actual block. The final stored kind must reflect that.
    prefix = 32 << 10
    for name, pixels in (("repeat", bytes((19, 65, 215)) * (size // 3)),
                         ("noise", noise), ("prefix", bytes(prefix) + noise[prefix:])):
        src = root / (name + ".png")
        src.write_bytes(original_png((width, height, 3, pixels), level=0))
        assert 4 << 20 < src.stat().st_size < 32 << 20
        old = hashlib.sha256(src.read_bytes()).digest()
        for fast in (False, True):
            case = name + ("-fast" if fast else "-standard")
            archive = root / (case + ".gsa")
            out = root / (case + "-out")
            run("pack", *(["--fast"] if fast else []), archive, src)
            row = json.loads(subprocess.check_output([cli, "list", "--json", archive]))["entries"][0]
            expected = "CPU-ZSTD" if name == "repeat" and not fast else "CPU-STORE"
            assert row["kind"] == expected, (case, row["kind"])
            if expected == "CPU-STORE":
                assert row["stored"] == row["size"] and "codec" not in row, row
            run("verify", archive)
            run("unpack", archive, out)
            assert hashlib.sha256((out / src.name).read_bytes()).digest() == old
            print("PASS", backend, case, expected, archive.stat().st_size, "B")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("mica", type=Path)
    p.add_argument("--backend", choices=("cpu", "cuda", "metal"), required=True)
    args = p.parse_args()
    with tempfile.TemporaryDirectory(prefix="mica-png-budget-") as folder:
        exercise(args.mica.resolve(strict=True), args.backend, Path(folder))
