#!/usr/bin/env python3
"""Benchmark shc on the local PNG corpus from https://qoiformat.org/benchmark/.

Compare the default Studio candidates on one image per group
  benchmark_qoi.py /path/qoi_benchmark_suite.tar --per-group 1

Measure all eligible images after a warm-up
  benchmark_qoi.py /path/qoi_benchmark_suite.tar --all --warmup --runs 5 --csv results.csv

The table uses median per-round totals with time ranges and peak process RSS.
Each measured pack and unpack includes CLI startup and I/O. Verification runs separately.
"""
import argparse
import csv
import hashlib
import math
import os
from collections import defaultdict
from contextlib import nullcontext
from pathlib import Path, PurePosixPath
import platform
from statistics import median
import struct
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory, TemporaryFile
from time import perf_counter

from PIL import Image, __version__ as pillow_version

BUILD = Path(__file__).resolve().parents[1] / "build"
BIN = BUILD / ("windows-x64/bin" if os.name == "nt" else "linux-x64/bin" if sys.platform == "linux" else "bin")
EXE = ".exe" if os.name == "nt" else ""
SHC = BIN / ("shc" + EXE)

# The common benchmark covers all fixed modes with full QOI measurements.
# The remaining six predictors can be included with --menu in benchmark-images.
CANDIDATES = ("vivid hue metalfit turbo speed fusion archive quick quality light chroma "
              "fitted prism pro dict jxl1 jxl jxl7 webp").split()


def environment():
    # Record the model and memory for cross-machine comparisons. No hostname,
    # serial number, user name or absolute filesystem paths are included.
    if os.name == "nt":
        import ctypes
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                            r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
            chip = winreg.QueryValueEx(key, "ProcessorNameString")[0].strip()
        kib = ctypes.c_ulonglong()
        if not ctypes.windll.kernel32.GetPhysicallyInstalledSystemMemory(ctypes.byref(kib)):
            raise ctypes.WinError()
        return dict(chip=chip, cores=os.cpu_count(), memory_bytes=kib.value * 1024,
                    machine=platform.machine(), windows=platform.version(),
                    gpu_selector=os.environ.get("MICA_GPU", "auto"),
                    python=platform.python_version(), pillow=pillow_version)
    if sys.platform == "linux":
        chip = platform.machine()
        try:
            for line in Path("/proc/cpuinfo").read_text().splitlines():
                if line.startswith("model name") and ":" in line:
                    chip = line.partition(":")[2].strip()
                    break
        except OSError:
            pass
        return dict(chip=chip, cores=os.cpu_count(), machine=platform.machine(), linux=platform.release(),
                    memory_bytes=os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE"),
                    gpu_selector=os.environ.get("MICA_GPU", "auto"),
                    python=platform.python_version(), pillow=pillow_version)

    def sysctl(key):
        return subprocess.check_output(["sysctl", "-n", key], text=True).strip()
    return dict(chip=sysctl("machdep.cpu.brand_string"), model=sysctl("hw.model"),
                cores=int(sysctl("hw.ncpu")), memory_bytes=int(sysctl("hw.memsize")),
                machine=platform.machine(), macos=platform.mac_ver()[0], pillow=pillow_version)


def histogram(bins, block):
    # Use Pillow's native histogram to count one grayscale sample per byte.
    with Image.frombytes("L", (len(block), 1), block) as samples:
        for i, n in enumerate(samples.histogram()):
            bins[i] += n


def entropy(bins):
    total = sum(bins)
    return -sum((n/total)*math.log2(n/total) for n in bins if n)


def positive(value):
    if int(value) < 1:
        raise argparse.ArgumentTypeError("expected a positive integer")
    return int(value)


def exclusion(data, webp):
    # The published tar includes high-depth and malformed PNGs. Do not
    # normalize them or let different modes silently run on different sets.
    header = data.read(26)
    if len(header) != 26 or not header.startswith(b"\x89PNG\r\n\x1a\n\0\0\0\rIHDR"):
        return "invalid PNG header"
    if header[24] > 8:
        return f"{header[24]}-bit PNG"
    if webp and max(struct.unpack(">II", header[16:24])) > 16383:
        return "exceeds WebP dimensions"
    data.seek(-12, 2)
    if data.read(12) != b"\0\0\0\0IEND\xae\x42\x60\x82":
        return "invalid PNG ending"
    data.seek(0)
    try:
        with Image.open(data, formats=["PNG"]) as image:
            if image.is_animated:
                return "animated PNG"
            image.verify()
    except (OSError, SyntaxError):
        return "invalid PNG or checksum"


def select(tar, limit, webp):
    # Never extract member paths. Read only regular PNG data under images/GROUP/.
    entries = {}
    for member in tar:
        path = PurePosixPath(member.name)
        if (member.isfile() and len(path.parts) == 3 and path.parts[0] == "images"
                and ".." not in path.parts and path.suffix.lower() == ".png"):
            if path in entries:
                raise ValueError(f"duplicate PNG {path}")
            entries[path] = member
    counts = defaultdict(int)
    selected = []
    skipped = 0
    for path, member in sorted(entries.items()):
        group = path.parts[1]
        with tar.extractfile(member) as f:
            reason = exclusion(f, webp)
        if reason:
            print(f"Excluded {path} ({reason})", file=sys.stderr)
            skipped += 1
        elif limit is None or counts[group] < limit:
            selected.append((group, path.as_posix(), member))
            counts[group] += 1
    if not selected:
        raise ValueError("no supported images/GROUP/*.png files in the tar")
    print(f"Selected {len(selected)}/{len(entries)} PNGs across {len(counts)} groups, "
          f"excluded {skipped} ineligible files")
    return selected


def windows_peak(process):
    # Use the child handle while it remains valid after wait(). Querying the
    # final process counters includes short-lived peaks, without polling.
    import ctypes as c
    from ctypes import wintypes as win

    class Counters(c.Structure):
        _fields_ = [("cb", win.DWORD), ("PageFaultCount", win.DWORD),
                    ("PeakWorkingSetSize", c.c_size_t), ("unused", c.c_size_t * 7)]

    counters = Counters()
    query = c.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
    query.argtypes = [win.HANDLE, c.POINTER(Counters), win.DWORD]
    query.restype = win.BOOL
    if not query(int(process._handle), c.byref(counters), c.sizeof(counters)):
        raise c.WinError(c.get_last_error())
    return counters.PeakWorkingSetSize


def timed(*command):
    # wait4 gives the peak RSS for this invocation, without timing a shell or
    # including previous subprocesses in the peak. Darwin reports bytes.
    with TemporaryFile() as log:
        start = perf_counter()
        with subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=log) as p:
            if os.name == "nt":
                p.wait()
                elapsed = perf_counter() - start
                peak = windows_peak(p)
            else:
                _, status, usage = os.wait4(p.pid, 0)
                elapsed = perf_counter() - start
                p.returncode = os.waitstatus_to_exitcode(status)
                peak = usage.ru_maxrss * (1 if sys.platform == "darwin" else 1024)
        if p.returncode:
            log.seek(0)
            raise ValueError(f"{command[1]} exited {p.returncode} {log.read().decode(errors='replace').strip()}")
        return elapsed, peak


def measure(shc, src, mode, size, rgba):
    with TemporaryDirectory(dir=src.parent) as scratch:
        packed, restored = Path(scratch) / "out.shc", Path(scratch) / "out.png"
        options = ["gsc1", "--pixels", "--fast"] if mode == "gsc1-fast" else (["gsc1", "--pixels"] if mode == "gsc1" else [mode])
        pack, pack_rss = timed(shc, "pack", *options, src, packed)
        unpack, unpack_rss = timed(shc, "unpack", packed, restored)
        timed(shc, "verify", packed)
        with Image.open(restored, formats=["PNG"]) as image:
            if image.size != size or image.convert("RGBA").tobytes() != rgba:
                raise ValueError("decoded dimensions or straight RGBA bytes differ")
        with packed.open("rb") as f:
            header = f.read(24)
        inner = header[16:] if header[:4] == b"SRA1" else header
        codec = inner[:4].decode("ascii")
        if codec == "JXL1":
            codec += f"-e{inner[4]}"
        return codec, packed.stat().st_size, pack, unpack, pack_rss, unpack_rss


def report(totals):
    print("group mode images PNG_B SHC_B saved% pack_s[range] unpack_s[range] pack_peak_B unpack_peak_B")
    for (group, mode), runs in sorted(totals.items(), key=lambda kv: (kv[0][0] == "TOTAL", kv[0])):
        cols = list(zip(*runs))
        count, original, packed = runs[0][0], runs[0][1], median(cols[2])
        times = [f"{median(c):.4f}[{min(c):.4f},{max(c):.4f}]" for c in cols[3:5]]
        print(group, mode, count, original, packed, f"{100*(1-packed/original):.2f}",
              *times, max(cols[5]), max(cols[6]))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tar", type=Path, nargs="?", default=BUILD / "benchmarks/qoi_benchmark_suite.tar",
                        help="local qoi_benchmark_suite.tar")
    sample = parser.add_mutually_exclusive_group()
    sample.add_argument("--per-group", type=positive, default=1, help="first N eligible PNGs by path (default 1)")
    sample.add_argument("--all", action="store_true", help="all supported images")
    parser.add_argument("--modes", nargs="+", default=CANDIDATES,
                        help="shc pack modes, defaulting to the common Studio candidates")
    parser.add_argument("--runs", type=positive, default=1, help="measured rounds per image")
    parser.add_argument("--warmup", action="store_true", help="one extra unreported round per image")
    parser.add_argument("--csv", type=Path, help="new CSV for per-image results")
    parser.add_argument("--shc", type=Path, default=Path(os.getenv("SHC_CLI", SHC)))
    args = parser.parse_args()
    if len(set(args.modes)) != len(args.modes):
        parser.error("duplicate modes")
    shc = args.shc.resolve(strict=True)
    totals = defaultdict(lambda: [[0]*7 for _ in range(args.runs)])
    manifest = hashlib.sha256()
    with tarfile.open(args.tar, "r:") as tar, TemporaryDirectory(prefix="mica-qoi-") as tmp:
        selected = select(tar, None if args.all else args.per_group, True)
        src = Path(tmp) / "input.png"
        print(subprocess.check_output([shc, "--version"], text=True).strip(),
              f"runs={args.runs} warmup={args.warmup} modes={','.join(args.modes)}", flush=True)
        output = args.csv.open("x", encoding="utf-8", newline="") if args.csv else nullcontext()
        with output as f:
            if f:
                writer = csv.writer(f)
                writer.writerow("group path sha256 width height run mode png_bytes codec shc_bytes "
                                "pack_s unpack_s pack_peak_bytes unpack_peak_bytes".split())
            for index, (group, path, member) in enumerate(selected):
                if index % 100 == 0:
                    print(f"[{index+1}/{len(selected)}] {path}", file=sys.stderr)
                with tar.extractfile(member) as data, src.open("wb") as out:
                    digest = hashlib.sha256()
                    while block := data.read(1 << 20):
                        digest.update(block)
                        out.write(block)
                sha = digest.hexdigest()
                manifest.update(f"{path}\t{member.size}\t{sha}\n".encode())
                with Image.open(src, formats=["PNG"]) as image:
                    size, rgba = image.size, image.convert("RGBA").tobytes()
                for run in range(0 if args.warmup else 1, args.runs+1):
                    # Rotate the first mode across images and measured rounds.
                    offset = (index + run - 1) % len(args.modes)
                    for mode in args.modes[offset:] + args.modes[:offset]:
                        try:
                            result = measure(shc, src, mode, size, rgba)
                        except (ValueError, OSError) as err:
                            raise ValueError(f"{path} {mode} round {run} – {err}") from err
                        if not run:
                            continue
                        if f:
                            writer.writerow((group, path, sha, *size, run, mode, member.size, *result))
                            f.flush()
                        for key in (group, "TOTAL"):
                            row = totals[key, mode][run-1]
                            for i, value in enumerate((1, member.size, *result[1:])):
                                row[i] = row[i] + value if i < 5 else max(row[i], value)
    print("Verified all selected RGBA pixels. Manifest SHA-256", manifest.hexdigest())
    report(totals)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as error:
        sys.exit(f"Benchmark failed – {error}")
