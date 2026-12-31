#!/usr/bin/env python3
"""Measure whole SHPACK archives on the shared QOI Benchmark Suite PNG subset.

The default is one image per group. Use --all --warmup --runs 5 for a full run.
All modes use the same eligible files as benchmark_qoi.py.
Only pack and unpack are timed. Verification, entropy and staging are separate.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
from statistics import fmean, median
import struct
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory

from benchmark_qoi import BIN, BUILD, EXE, entropy, environment, histogram, select, timed, positive

GROUPS = frozenset("""
    icon_512 icon_64 photo_kodak photo_tecnick photo_wikipedia pngimg
    screenshot_game screenshot_web textures_photo textures_pk textures_pk01
    textures_pk02 textures_plants
""".split())


def stage(path, folder, limit):
    """Write regular files under known directories, ignoring all tar metadata."""
    folder.mkdir()
    expected = {}
    manifest = hashlib.sha256()
    pixels = 0
    with tarfile.open(path, "r:") as tar:
        for group, name, member in select(tar, limit, True):
            leaf = PurePosixPath(name).name
            if (group not in GROUPS or name != f"images/{group}/{leaf}" or not member.isfile()
                    or not leaf.lower().endswith(".png") or "\\" in leaf or ":" in leaf):
                raise ValueError(f"unexpected suite path {name!r}")
            rel = f"{group}/{leaf}"
            (folder / group).mkdir(exist_ok=True)
            digest = hashlib.sha256()
            with tar.extractfile(member) as src, (folder / rel).open("xb") as dst:
                while block := src.read(1 << 20):
                    if not dst.tell():
                        w, h = struct.unpack(">II", block[16:24])
                        pixels += w * h
                    digest.update(block)
                    dst.write(block)
                if dst.tell() != member.size:
                    raise ValueError(f"incomplete input {name}")
            sha = digest.hexdigest()
            expected[rel] = (member.size, sha)
            # Same paths and canonical ordering as the single-image benchmark.
            manifest.update(f"{name}\t{member.size}\t{sha}\n".encode())
    return expected, pixels, manifest.hexdigest()


def check_tree(folder, expected):
    directories = {name.split("/", 1)[0] for name in expected}
    seen = set()
    for path in folder.rglob("*"):
        name = path.relative_to(folder).as_posix()
        if path.is_symlink():
            raise ValueError(f"unexpected symbolic link {name}")
        if path.is_dir() and name in directories:
            continue
        if name not in expected or not path.is_file():
            raise ValueError(f"unexpected extracted entry {name}")
        with path.open("rb") as f:
            actual = (path.stat().st_size, hashlib.file_digest(f, "sha256").hexdigest())
        if actual != expected[name]:
            raise ValueError(f"restored bytes differ for {name}")
        seen.add(name)
    if missing := expected.keys() - seen:
        raise ValueError(f"missing restored file {min(missing)}")


def file_entropy(path):
    # Include the SHPACK header, stored blocks, compressed index and footer.
    bins = [0] * 256
    with path.open("rb") as f:
        while block := f.read(1 << 20):
            histogram(bins, block)
    return entropy(bins)


def measure(cli, source, work, flags, jobs, expected, pixels, original):
    pack, out = work / "images.shpack", work / "restored"
    enc, enc_peak = timed(cli, "pack", *jobs, *flags, pack, source)
    dec, dec_peak = timed(cli, "unpack", *jobs, pack, out)
    timed(cli, "verify", *jobs, pack)
    check_tree(out, expected)
    info = json.loads(subprocess.check_output([cli, "info", pack]))
    native = "--metal" in flags or "--cuda" in flags
    if native and info.get("format") != "GSA1":
        raise ValueError("expected a native GPU archive")
    size = pack.stat().st_size
    files = [row for row in info["entries"] if row["kind"] != "dir"]
    indexed = {row["path"]: (row["size"], row["sha256"]) for row in files}
    if (len(files) != len(expected) or indexed != expected
            or info["original"] != original or info["packed"] != size):
        raise ValueError("shpack info differs from the input manifest or archive size")
    kinds = Counter(row["kind"] for row in files)
    # A GPB1 original is a deliberate byte-preserving record. Count it
    # separately from device-coded frames and legacy compression fallbacks.
    ordinary = {k: kinds[k] for k in ("store", "zstd") if kinds[k]}
    return dict(archive_bytes=size, bytes_per_image=size / len(files), bpp=8 * size / pixels,
                saved_pct=100 * (1 - size / original), h0_bits_per_byte=file_entropy(pack),
                pack_s=enc, unpack_s=dec, pack_ms_per_image=1000 * enc / len(files),
                unpack_ms_per_image=1000 * dec / len(files), pack_mpix_s=pixels / enc / 1e6,
                unpack_mpix_s=pixels / dec / 1e6, pack_peak_bytes=enc_peak, unpack_peak_bytes=dec_peak,
                verified_files=len(files), kinds=dict(kinds), ordinary_kinds=ordinary,
                fallback_kinds={} if native or "--fast" in flags else ordinary,
                codecs=dict(Counter(row["codec"] for row in files if row.get("codec"))))


def summarize(mode, rows):
    means = {key: fmean(row[key] for row in rows) for key in (
        "archive_bytes", "bytes_per_image", "bpp", "saved_pct", "h0_bits_per_byte",
        "pack_s", "unpack_s", "pack_ms_per_image", "unpack_ms_per_image", "pack_mpix_s", "unpack_mpix_s")}
    print(f"{mode}  {means['archive_bytes']:.1f} B  {means['bytes_per_image']:.1f} B/image  "
          f"{means['bpp']:.4f} bpp  saved {means['saved_pct']:+.2f}%  "
          f"H0 {means['h0_bits_per_byte']:.5f} bits/byte")
    summary = {"mean": means}
    for phase in ("pack", "unpack"):
        times = [row[phase + "_s"] for row in rows]
        peak = max(row[phase + "_peak_bytes"] for row in rows)
        summary[phase] = dict(median_s=median(times), min_s=min(times), max_s=max(times), peak_bytes=peak)
        print(f"  {phase}  {fmean(times):.4f} s  {means[phase+'_ms_per_image']:.3f} ms/image  "
              f"{means[phase+'_mpix_s']:.2f} MP/s  median {median(times):.4f} s  "
              f"range [{min(times):.4f}, {max(times):.4f}] s  peak {peak} B")
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tar", type=Path, nargs="?", default=BUILD / "benchmarks/qoi_benchmark_suite.tar")
    sample = parser.add_mutually_exclusive_group()
    sample.add_argument("--per-group", type=positive, default=1)
    sample.add_argument("--all", action="store_true")
    modes = ("fast", "balanced", "max")
    parser.add_argument("--modes", nargs="+", choices=(*modes, "cuda", "cuda-fast", "metal", "metal-fast"), default=modes)
    parser.add_argument("--budget", type=positive, default=60, help="extra trial seconds for max")
    parser.add_argument("--runs", type=positive, default=1)
    parser.add_argument("--warmup", action="store_true")
    parser.add_argument("--jobs", type=int, choices=range(1, 9))
    parser.add_argument("--cpu", action="store_true", help="disable GPU work during packing")
    parser.add_argument("--shpack", type=Path, default=Path(os.getenv("SHPACK_CLI", BIN / ("shpack" + EXE))))
    parser.add_argument("--json", type=Path, help="new JSON file for all runs and summaries")
    args = parser.parse_args()
    if len(set(args.modes)) != len(args.modes) or args.budget > 86400:
        parser.error("use distinct modes and a budget of 1 to 86400 seconds")
    if args.cpu and any(mode.startswith(("cuda", "metal")) for mode in args.modes):
        parser.error("Native GPU archive modes cannot run with --cpu")
    if args.json and args.json.exists():
        parser.error("choose a new JSON output path")
    cli = args.shpack.resolve(strict=True)
    version = subprocess.check_output([cli, "--version"], text=True).strip()
    flags = {"fast": ["--fast"], "balanced": [], "max": ["--max", "--budget", str(args.budget)],
             "cuda": ["--cuda"], "cuda-fast": ["--cuda", "--fast"],
             "metal": ["--metal"], "metal-fast": ["--metal", "--fast"]}
    if args.cpu:
        for mode in flags:
            flags[mode].append("--cpu")
    jobs = ["--jobs", str(args.jobs)] if args.jobs else []
    limit = None if args.all else args.per_group
    results = defaultdict(list)
    with TemporaryDirectory(prefix="mica-qoi-archive-") as tmp:
        source = Path(tmp) / "images"
        expected, pixels, digest = stage(args.tar, source, limit)
        original = sum(size for size, _ in expected.values())
        print(f"{version}  {len(expected)} PNGs  {original} B  {pixels} pixels\nManifest SHA-256 {digest}")
        for run in range(0 if args.warmup else 1, args.runs + 1):
            offset = (run - 1) % len(args.modes)
            for mode in args.modes[offset:] + args.modes[:offset]:
                print(f"{mode}  {'round '+str(run) if run else 'warm-up'}", flush=True)
                with TemporaryDirectory(dir=tmp) as work:
                    row = measure(cli, source, Path(work), flags[mode], jobs, expected, pixels, original)
                if run:
                    results[mode].append(row)
                    print(f"  {row['archive_bytes']} B  verified {row['verified_files']} files  "
                          f"kinds {row['kinds']}  codecs {row['codecs']}  "
                          f"fallback {row['fallback_kinds']}", flush=True)
    print("Mean results by mode, including all archive bytes")
    summary = {mode: summarize(mode, results[mode]) for mode in args.modes}
    if args.json:
        report = dict(shpack=version, environment=environment(), manifest_sha256=digest, images=len(expected), pixels=pixels,
                      png_bytes=original, per_group=limit, jobs=args.jobs, max_budget_s=args.budget, cpu_only=args.cpu,
                      warmup=args.warmup, runs=args.runs, results=results, summary=summary)
        with args.json.open("x", encoding="utf-8") as out:
            json.dump(report, out, ensure_ascii=False, indent=2)
            out.write("\n")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as error:
        sys.exit(f"Archive benchmark failed – {error}")
