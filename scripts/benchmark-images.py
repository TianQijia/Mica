#!/usr/bin/env python3
"""Compare lossless still images in memory and measure JPEG Q75 separately.

Build with make benchmark-tools on macOS or MICA_BUILD_BENCHMARK on Windows. Use --all for
the common WebP-compatible PNG set, or --per-group 3 for 39 pictures.
"""
import argparse
from collections import Counter, defaultdict
from contextlib import nullcontext
import csv
import hashlib
import io
import json
import math
import os
from pathlib import Path
from statistics import fmean, median
import struct
import subprocess
import sys
import tarfile

from PIL import Image

from benchmark_qoi import BIN, BUILD, EXE, CANDIDATES, entropy, environment, histogram, select, positive
from benchmarks.record import mark_frontier

ROOT = Path(__file__).resolve().parents[1]
REFERENCES = "png jxl-e1 jxl-e3 jxl-e7 webp-z4 jpeg-q75".split()
COMPARISON = REFERENCES + CANDIDATES
# These two pairs use the same SHC stream format and model on CPU and GPU.
# Keep the original worker keys in the report for cross-platform comparisons.
PAIRED = "cpu metal fastcpu fastmetal".split()
MENU = ("turbo speed archive jxl1 jxl jxl7 webp hue vivid metalfit fusion dict quick quality light "
        "chroma pro fitted prism dense context fastmetal fastcpu metal cpu").split()
assert len(MENU) == 25 and set(MENU) == set(CANDIDATES + PAIRED + ["dense", "context"])
ALIASES = {"gpu": "metal", "fastgpu": "fastmetal", "gpufit": "metalfit"}


class Stats:
    def __init__(self):
        self.pixels = self.original = self.sse = 0
        self.histogram = [0]*256
        self.enc = []
        self.dec = []
        self.routes = Counter()

    def add(self, pixels, original, rows):
        self.pixels += pixels
        self.original += original
        self.enc.append(median(row[1] for row in rows)/1e6)
        self.dec.append(median(row[2] for row in rows)/1e6)
        for route, _, _, sse, bins in rows:
            self.routes[route] += 1
            self.sse += sse
            for i, n in enumerate(bins):
                self.histogram[i] += n

    def summarize(self, rounds, name):
        n = len(self.enc)
        size = sum(self.histogram) / rounds
        p95 = math.ceil(.95*n)-1
        result = dict(images=n, pixels=self.pixels, png_bytes=self.original,
                      output_bytes=size, bytes_per_image=size/n, bpp=8*size/self.pixels,
                      saved_pct=100*(1-size/self.original), h0_bits_per_byte=entropy(self.histogram),
                      encode_ms=fmean(self.enc), decode_ms=fmean(self.dec),
                      encode_p95_ms=sorted(self.enc)[p95], decode_p95_ms=sorted(self.dec)[p95],
                      routes=dict(self.routes))
        if name == "jpeg-q75":
            result["rgb_psnr_db"] = (10*math.log10(255**2*3*self.pixels*rounds/self.sse)
                                     if self.sse else None)
        return result


def table(totals, rounds):
    rows = {name: t.summarize(rounds, name) for name, t in totals.items()}
    mark_frontier(rows)
    return rows


def trial(process, raster, modes, count, path, writer, common):
    w, h, c, data = raster
    process.stdin.write(struct.pack("<III", w, h, c))
    process.stdin.write(data)
    process.stdin.flush()
    seen = set()
    by_mode = defaultdict(list)
    expected = {(mode, i) for mode in modes if mode != "jpeg-q75" or c == 3
                for i in range(1, count+1)}
    for line in process.stdout:
        if line == b"END\n":
            break
        row = line.decode("ascii").split()
        run, mode, route = int(row[0]), row[1], row[2]
        size, enc, dec, sse = map(int, row[3:7])
        bins = list(map(int, row[7:]))
        if ((mode, run) not in expected or (mode, run) in seen or
                len(bins) != 256 or sum(bins) != size or min(size, enc, dec) <= 0):
            raise ValueError(f"unexpected result for {path} {mode} {run}")
        seen.add((mode, run))
        by_mode[mode].append((route, enc, dec, sse, bins))
        if writer:
            writer.writerow((*common, w, h, c, run, mode, route, size, enc, dec, sse, entropy(bins)))
    else:
        raise ValueError(f"worker stopped on {path}")
    if seen != expected:
        raise ValueError(f"incomplete results for {path}")
    return by_mode


def display(title, rows):
    print(title)
    print("mode images bytes B/image bpp H0 encode_ms decode_ms front_or_psnr")
    for mode, row in sorted(rows.items(), key=lambda item: item[1]["output_bytes"]):
        print(mode, row["images"], f"{row['output_bytes']:.1f}", f"{row['bytes_per_image']:.1f}",
              *(f"{row[key]:.5f}" for key in ("bpp", "h0_bits_per_byte", "encode_ms", "decode_ms")),
              row.get("rgb_psnr_db") if mode == "jpeg-q75" else "*" if row["front"] else "")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tar", type=Path, nargs="?", default=BUILD / "benchmarks/qoi_benchmark_suite.tar")
    sample = parser.add_mutually_exclusive_group()
    sample.add_argument("--per-group", type=positive, default=1)
    sample.add_argument("--all", action="store_true")
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--menu", action="store_true",
                           help="measure all 25 fixed menu options, including the GPU modes")
    selection.add_argument("--modes", nargs="+", choices=REFERENCES + MENU + ["gsc1", "gsc1-fast"], default=COMPARISON,
                           type=lambda key: ALIASES.get(key, key),
                           help="defaults to 19 Studio modes and standard formats. "
                                "Use cpu gpu fastcpu fastgpu for paired PYM1 and PYF1 measurements. "
                                "Use gsc1 with the optional CUDA worker on Windows x64.")
    parser.add_argument("--runs", type=positive, default=1)
    parser.add_argument("--warmup", action="store_true", help="add one untimed run per image and mode")
    parser.add_argument("--csv", type=Path, help="new file for per-image measurements")
    parser.add_argument("--json", type=Path, help="new file for aggregate and per-group tables")
    parser.add_argument("--worker", type=Path, default=Path(os.getenv("MICA_BENCH", BIN / ("mica-bench" + EXE))))
    args = parser.parse_args()
    modes = MENU if args.menu else args.modes
    if len(set(modes)) != len(modes):
        parser.error("use distinct modes")
    if any(p and p.exists() for p in (args.json, args.csv)) or (args.json and args.json == args.csv):
        parser.error("choose new output paths")
    worker = args.worker.resolve(strict=True)
    manifest = hashlib.sha256()
    original = [0]*256
    pixels = 0
    host = environment()
    totals = defaultdict(Stats)
    opaque = defaultdict(Stats)
    groups = defaultdict(lambda: defaultdict(Stats))
    opaque_groups = defaultdict(lambda: defaultdict(Stats))
    limit = None if args.all else args.per_group
    output = args.csv.open("x", encoding="utf-8", newline="") if args.csv else nullcontext()
    command = [worker, str(args.runs), str(int(args.warmup)), *modes]
    with output as log, tarfile.open(args.tar, "r:") as tar:
        # Always apply the same gates, even on a rerun of a single codec.
        selected = select(tar, limit, True)
        writer = csv.writer(log) if log else None
        if writer:
            writer.writerow("group path sha256 png_bytes width height channels run mode route "
                            "output_bytes encode_ns decode_ns rgb_sse h0_bits_per_byte".split())
        print(f"runs={args.runs} warmup={args.warmup} modes={','.join(modes)}", flush=True)
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            for i, (group, path, member) in enumerate(selected):
                if i % 25 == 0:
                    print(f"[{i+1}/{len(selected)}] {path}", file=sys.stderr, flush=True)
                with tar.extractfile(member) as f:
                    src = f.read()
                sha = hashlib.sha256(src).hexdigest()
                histogram(original, src)
                manifest.update(f"{path}\t{member.size}\t{sha}\n".encode())
                with Image.open(io.BytesIO(src), formats=["PNG"]) as image:
                    im = image.convert("RGBA")
                    if im.getextrema()[3] == (255, 255):
                        im = im.convert("RGB")
                    w, h = im.size
                    pixels += w*h
                    channels = len(im.mode)
                    data = im.tobytes()
                common = (group, path, sha, member.size)
                rows = trial(proc, (w, h, channels, data), modes, args.runs, path, writer, common)
                for mode, trials in rows.items():
                    if mode != "jpeg-q75":
                        totals[mode].add(w*h, member.size, trials)
                        groups[group][mode].add(w*h, member.size, trials)
                    if channels == 3:
                        opaque[mode].add(w*h, member.size, trials)
                        opaque_groups[group][mode].add(w*h, member.size, trials)
                if log:
                    log.flush()
            proc.stdin.close()
            if proc.wait():
                raise ValueError("codec worker failed")
    report = dict(manifest_sha256=manifest.hexdigest(), images=len(selected),
                  runs=args.runs, warmup=args.warmup, per_group=limit,
                  suite_version=(ROOT / "VERSION").read_text().strip(),
                  environment=host, pixels=pixels, png_bytes=sum(original),
                  original_bpp=8*sum(original)/pixels, original_h0_bits_per_byte=entropy(original),
                  comparison=table(totals, args.runs), opaque=table(opaque, args.runs),
                  groups={group: table(rows, args.runs) for group, rows in groups.items()},
                  opaque_groups={group: table(rows, args.runs) for group, rows in opaque_groups.items()})
    print("Verified lossless round trips. Manifest SHA-256", manifest.hexdigest())
    display("Lossless", report["comparison"])
    if "jpeg-q75" in modes:
        display("Opaque RGB subset, JPEG Q75 is lossy", report["opaque"])
    if args.json:
        with args.json.open("x", encoding="utf-8") as out:
            json.dump(report, out, indent=2, allow_nan=False)
            out.write("\n")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, tarfile.TarError) as error:
        sys.exit(f"Image benchmark failed – {error}")
