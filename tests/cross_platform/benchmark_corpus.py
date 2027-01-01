"""Measure real GSA operations and compare every restored file (Python 3.11+).

python benchmark_corpus.py MICA INPUT NEW_RESULTS --backend cpu --jobs 1 2 4 8
Pass one extracted case directory, not the enclosing ZIP or its manifests.
Keeps reports and removes only temporary output made by the benchmark.
"""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile
import time


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def manifest(root):
    files, dirs = {}, []
    for p in sorted(root.rglob("*")):
        if p.name == ".DS_Store":
            continue
        if p.is_symlink():
            raise ValueError("Use an extracted regular corpus")
        path = p.relative_to(root).as_posix()
        if p.is_dir():
            dirs.append(path)
        else:
            files[path] = [p.stat().st_size, sha(p)]
    return dict(files=files, directories=sorted(dirs))


def tree_hash(tree):
    stable = json.dumps(tree, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
    return hashlib.sha256(stable.encode("utf-8")).hexdigest()


def peak_and_wait(proc):
    # Measure this invocation, not the largest of all prior child processes.
    if os.name != "nt":
        _, status, usage = os.wait4(proc.pid, 0)
        proc.returncode = os.waitstatus_to_exitcode(status)
        return usage.ru_maxrss * (1 if sys.platform == "darwin" else 1024)
    import ctypes as c
    from ctypes import wintypes as w

    class Counters(c.Structure):
        _fields_ = [("size", w.DWORD), ("faults", w.DWORD),
                    ("peak", c.c_size_t), ("other", c.c_size_t * 7)]
    api = c.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
    api.argtypes = [w.HANDLE, c.POINTER(Counters), w.DWORD]
    info = Counters(size=c.sizeof(Counters))
    if not api(int(proc._handle), c.byref(info), info.size):
        raise c.WinError(c.get_last_error())
    proc.wait()
    return info.peak


def write(path, obj):
    with path.open("x", encoding="utf-8") as f:
        json.dump(obj, f, indent=2, ensure_ascii=False)
        f.write("\n")


def run(exe, env, backend, jobs, log, op, *paths, fast=False):
    preset = ["--fast"] if fast and op == "pack" else []
    cmd = [exe, op, "--backend", backend, "--jobs", str(jobs), *preset, *paths]
    start = time.perf_counter_ns()
    events, diagnostics, progress = [], [], []
    with subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as proc:
        for raw in proc.stdout:
            t = (time.perf_counter_ns() - start) // 1000
            line = raw.decode("utf-8", "replace").rstrip("\r\n")
            events.append((t, line))
            if line.startswith("SHP_PROGRESS\t"):
                row = line.split("\t")
                if len(row) != 6:
                    raise ValueError("Bad machine progress record")
                progress.append((t, int(row[1]), int(row[2]), row[4], row[5]))
            if line.startswith(("MICA_VERIFY_STATS ", "MICA_MIXED_STATS ", "MICA_PNG_STATS ")):
                fields = line.split()
                stats = dict(source=fields[0], t_us=t)
                if fields[0] == "MICA_MIXED_STATS":
                    stats["operation"] = fields.pop(1)
                for entry in fields[1:]:
                    key, value = entry.split("=", 1)
                    stats[key] = int(value)
                diagnostics.append(stats)
        peak = peak_and_wait(proc)
    elapsed = (time.perf_counter_ns() - start) // 1000
    write(log, dict(exit=proc.returncode, elapsed_us=elapsed, peak_bytes=peak, events=events))
    if proc.returncode:
        raise RuntimeError(f"{op} failed, see {log}")
    values = [x[1] for x in progress]
    if not values or values != sorted(values) or values[-1] != 100 or values.count(100) != 1:
        raise ValueError(f"Invalid progress sequence in {log}")
    if op != "verify" and not paths[0 if op == "pack" else 1].exists():
        raise ValueError("Missing published output")
    # Wall time between CLI lines includes buffering and process scheduling.
    boundary = next((s["t_us"] for s in diagnostics if s.get("operation") == "gsa-pack"), elapsed)
    gaps = [(b[0] - a[0], a[1], b[1], b[4]) for a, b in zip(progress, progress[1:])
            if b[0] <= boundary]
    return dict(wall_us=elapsed, peak_bytes=peak, progress_records=len(values),
                largest_gap=max(gaps, default=None), diagnostics=diagnostics)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("mica", type=Path)
    ap.add_argument("input", type=Path)
    ap.add_argument("output", type=Path)
    ap.add_argument("--backend", choices=["cpu", "cuda", "metal"], required=True)
    ap.add_argument("--jobs", type=int, choices=range(1, 9), nargs="+", default=[1, 8])
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--fast", action="store_true", help="use the fast preset for packing only")
    ap.add_argument("--gpu-mib", type=int, help="device budget ceiling, in MiB")
    ap.add_argument("--host-mib", type=int, help="host budget ceiling, in MiB")
    ap.add_argument("--case-id", help="require this input to match a named corpus-v1.json case")
    args = ap.parse_args()
    exe, src, out = (p.resolve() for p in (args.mica, args.input, args.output))
    if not src.is_dir() or out.is_relative_to(src) or args.repeat < 1 or len(set(args.jobs)) != len(args.jobs):
        ap.error("Choose an input folder, separate new output, positive repeats and distinct jobs")
    if args.host_mib is not None and args.host_mib <= 0:
        ap.error("--host-mib requires a positive ceiling")
    if args.gpu_mib is not None and (args.backend == "cpu" or args.gpu_mib <= 0):
        ap.error("--gpu-mib requires a positive ceiling and a GPU")
    expected = manifest(src)
    digest = tree_hash(expected)
    if args.case_id:
        reference = Path(__file__).with_name("corpus-v1.json")
        cases = json.loads(reference.read_text(encoding="utf-8"))["cases"]
        if args.case_id not in cases or cases[args.case_id]["tree_sha256"] != digest:
            ap.error("Input differs from corpus v1, check the case directory and its SHA256SUMS")
    size = sum(n for n, _ in expected["files"].values())
    env = dict(os.environ, SHPACK_PROGRESS="1", MICA_MIXED_STATS="1", MICA_VERIFY_STATS="1",
               MICA_PNG_STATS="1", MICA_GPU=args.backend, MICA_VERIFY_BACKEND="auto")
    for key in ("MICA_METAL_MEMORY_MIB", "MICA_CUDA_MEMORY_MIB", "SHC_MEMORY_BUDGET_MIB"):
        env.pop(key, None)
    if args.gpu_mib:
        env[f"MICA_{args.backend.upper()}_MEMORY_MIB"] = str(args.gpu_mib)
    if args.host_mib:
        env["SHC_MEMORY_BUDGET_MIB"] = str(args.host_mib)
    out.mkdir(parents=True)
    devices = subprocess.check_output([exe, "devices", "--backend", args.backend], env=env)
    write(out / "input.json", expected)
    write(out / "machine.json", dict(system=platform.system(), release=platform.release(),
          machine=platform.machine(), processors=os.cpu_count(), executable=sha(exe),
          requested=args.backend, device=devices.decode("utf-8"), gpu_mib=args.gpu_mib,
          host_mib=args.host_mib, fast=args.fast, original_bytes=size,
          case=args.case_id or src.name, tree_sha256=digest))
    for trial in range(1, args.repeat + 1):
        for jobs in (args.jobs if trial % 2 else reversed(args.jobs)):
            folder = out / f"r{trial}-j{jobs}"
            folder.mkdir()
            with tempfile.TemporaryDirectory(dir=folder) as tmp:
                archive, restored = Path(tmp) / "out.gsa", Path(tmp) / "restored"
                row = dict(trial=trial, jobs=jobs, original_bytes=size)
                for op, paths in (("pack", (archive, src)), ("verify", (archive,)),
                                  ("unpack", (archive, restored))):
                    row[op] = run(exe, env, args.backend, jobs, folder / f"{op}.json",
                                  op, *paths, fast=args.fast)
                listing = json.loads(subprocess.check_output([exe, "list", "--json", archive],
                                     env=dict(env, MICA_VERIFY_STATS="0")))
                write(folder / "index.json", listing)
                row["formats"] = Counter(e["kind"] for e in listing["entries"])
                if manifest(restored) != expected:
                    raise ValueError(f"Restored contents differ in {folder}")
                row["archive_sha256"] = sha(archive)
                row["packed_bytes"] = archive.stat().st_size
                row["packed_fraction"] = row["packed_bytes"] / size if size else None
                row["exact"] = True
                with (out / "runs.jsonl").open("a", encoding="utf-8") as f:
                    print(json.dumps(row, ensure_ascii=False), file=f)
                print(src.name, args.backend, trial, jobs, row["packed_bytes"],
                      *(round(row[k]["wall_us"]/1000, 1) for k in ("pack", "verify", "unpack")),
                      "ms exact", flush=True)


if __name__ == "__main__":
    main()
