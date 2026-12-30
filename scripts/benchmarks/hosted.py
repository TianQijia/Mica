#!/usr/bin/env python3
"""Run one manual QOI job or assemble its checked, downloadable reports."""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import sys
from tempfile import TemporaryDirectory

from record import LABELS, mark_frontier, write_tables

SCRIPTS = Path(__file__).resolve().parents[1]
TAR = SCRIPTS.parent / "build/benchmarks/qoi_benchmark_suite.tar"
URL = "https://qoiformat.org/benchmark/qoi_benchmark_suite.tar"
TAR_SHA256 = "00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d"
# The sample selects the first eligible image per group. Both sets include
# PNGs with alpha. Only the lossy JPEG control uses the opaque subset.
SETS = {
    "sample": (13, 9, "765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d"),
    "full": (2843, 2127, "019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b"),
}
# Each full job handles every image for its codecs, preserving pooled H0
# and exact latency percentiles without combining per-file histograms.
PARTS = {
    "standard": "png jxl-e1 jxl-e3 jxl-e7 webp-z4 jpeg-q75 jxl1 jxl jxl7 webp".split(),
    "studio": "turbo speed fusion archive quick quality light fitted prism pro dict".split(),
    "chroma": ["chroma"],
}
MODES = {**PARTS, "sample": [mode for part in PARTS.values() for mode in part]}


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def corpus():
    if not TAR.exists():
        TAR.parent.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=TAR.parent) as tmp:
            download = Path(tmp) / TAR.name
            subprocess.run(["curl", "-fsSL", "--retry", "3", "--proto", "=https",
                            URL, "-o", download], check=True)
            if sha(download) != TAR_SHA256:
                raise ValueError("Downloaded QOI suite has the wrong SHA-256")
            download.rename(TAR)
    elif sha(TAR) != TAR_SHA256:
        raise ValueError("Cached QOI suite has the wrong SHA-256")
    return TAR


def save(path, data):
    with path.open("x", encoding="utf-8", newline="\n") as f:
        json.dump(data, f, ensure_ascii=False, indent=2, allow_nan=False)
        f.write("\n")


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def run(part, bindir, dest):
    worker = bindir / ("mica-bench.exe" if os.name == "nt" else "mica-bench")
    shpack = bindir / ("shpack.exe" if os.name == "nt" else "shpack")
    flags = ["--per-group", "1"] if part == "sample" else ["--all"]
    dest.mkdir(parents=True, exist_ok=False)
    tar = corpus()
    env = dict(os.environ, MICA_GPU="cpu", SHPACK_PROGRESS="0", PYTHONUTF8="1")

    def measure(script, *args):
        subprocess.run([sys.executable, "-B", "-u", SCRIPTS / script, tar, *flags, *args],
                       check=True, env=env)

    if part in ("sample", "standard"):
        measure("benchmark-archive.py", "--shpack", shpack, "--cpu", "--budget", "60", "--jobs", "5",
                "--json", dest / "archive.json")
    measure("benchmark-images.py", "--worker", worker, "--modes", *MODES[part],
            "--csv", dest / "trials.csv", "--json", dest / "images.json")
    save(dest / "part.json", dict(part=part, system=platform.system(), arch=platform.machine(),
                                 revision=os.environ.get("GITHUB_SHA"), run_id=os.environ.get("GITHUB_RUN_ID"),
                                 worker_sha256=sha(worker), shpack_sha256=sha(shpack), tar_sha256=TAR_SHA256))


def tables(report):
    yield "full", report["comparison"]
    yield "opaque", report["opaque"]
    for key in ("groups", "opaque_groups"):
        for group, rows in report[key].items():
            yield (key, group), rows


def check_trials(rows, modes, digest):
    """Recompute the source manifest from the log, including the JPEG eligibility check."""
    files, seen = {}, {}
    for r in rows:
        path, mode = r["path"], r["mode"]
        meta = (r["png_bytes"], r["sha256"], r["channels"])
        file_modes = seen.setdefault(path, set())
        if (r["run"] != "1" or r["channels"] not in ("3", "4") or mode in file_modes
                or files.setdefault(path, meta) != meta or int(r["output_bytes"]) <= 0
                or min(int(r["encode_ns"]), int(r["decode_ns"])) <= 0
                or (mode != "jpeg-q75" and int(r["rgb_sse"]) != 0)):
            raise ValueError(f"Invalid measurement for {path} in {mode}")
        file_modes.add(mode)
    manifest = hashlib.sha256()
    for path, (size, sha256, channels) in sorted(files.items()):
        expected = modes if channels == "3" else modes - {"jpeg-q75"}
        if seen[path] != expected:
            raise ValueError(f"Incomplete mode set for {path}")
        manifest.update(f"{path}\t{size}\t{sha256}\n".encode())
    if manifest.hexdigest() != digest:
        raise ValueError("Trial log and input manifest disagree")


def summary(images, archive, metadata, kind):
    first = next(iter(metadata.values()))
    head = [f"## QOI · {kind} · {first['system']} {first['arch']} · CPU",
            "", f"Commit `{first['revision']}` · {images['images']:,} PNGs · "
            f"{images['pixels']:,} pixels · {len(images['groups'])} groups",
            "", f"Manifest SHA-256 `{images['manifest_sha256']}`",
            "", "One pass per mode. The full run uses separate runners for the three mode groups.",
            "Runner CPUs and load can vary. Treat small timing differences as provisional.",
            "GPU training is excluded. ◆ marks the lossless frontier for this CPU selection.",
            "单轮 CPU 实测，完整测试分三组机器运行。◆ 仅比较本次纳入的无损编码器。",
            "", "| Job | Processor | Cores | Memory GiB |", "|---|---|---:|---:|"]
    for part, env in images["environment"].items():
        head.append(f"| {part} | {env['chip']} | {env['cores']} | {env['memory_bytes']/2**30:.1f} |")
    head += ["", "### Lossless images · 无损单图", "",
             "| Mode | MiB | bpp | Encode ms | Decode ms |", "|---|---:|---:|---:|---:|"]
    for mode, row in images["comparison"].items():
        head.append(f"| {'◆ ' if row['front'] else ''}{LABELS[mode]} | {row['output_bytes']/2**20:.2f} | "
                    f"{row['bpp']:.3f} | {row['encode_ms']:.3f} | {row['decode_ms']:.3f} |")
    head += ["", "### Archive · 原文件归档", "",
             "| Mode | MiB | Saved | Pack s | Unpack s | Verified |", "|---|---:|---:|---:|---:|---:|"]
    for mode, values in archive["results"].items():
        row, = values
        head.append(f"| {mode} | {row['archive_bytes']/2**20:.2f} | {row['saved_pct']:.2f}% | "
                    f"{row['pack_s']:.2f} | {row['unpack_s']:.2f} | {row['verified_files']} |")
    return "\n".join(head)+"\n"


def collect(kind, source, dest):
    expected = list(PARTS) if kind == "full" else ["sample"]
    count, opaque, digest = SETS[kind]
    folders, metadata = {}, {}
    for path in source.rglob("part.json"):
        item = load(path)
        name = item["part"]
        if name in folders or name not in expected or item["tar_sha256"] != TAR_SHA256:
            raise ValueError("Unexpected, duplicate or incompatible benchmark part")
        folders[name], metadata[name] = path.parent, item
    if sorted(folders) != sorted(expected):
        raise ValueError("Incomplete benchmark jobs")
    for field in ("system", "arch", "revision", "run_id", "worker_sha256", "shpack_sha256"):
        if len({m[field] for m in metadata.values()}) != 1:
            raise ValueError(f"Cannot mix results with a different {field}")

    archive = load(folders[expected[0]] / "archive.json")
    if (not archive["cpu_only"] or set(archive["results"]) != {"fast", "balanced", "max"}
            or archive["runs"] != 1 or archive["warmup"]):
        raise ValueError("Expected all three CPU archive modes in a single pass")
    images, environments, trials = {}, {}, []
    for name in expected:
        current = load(folders[name] / "images.json")
        if (current["manifest_sha256"] != digest or current["images"] != count
                or current["runs"] != 1 or current["warmup"] or len(current["groups"]) != 13):
            raise ValueError(f"Unexpected samples or run count in {name}")
        modes = set(MODES[name])
        if (current["comparison"].keys() != modes - {"jpeg-q75"} or current["opaque"].keys() != modes
                or any(row["images"] != opaque for row in current["opaque"].values())):
            raise ValueError(f"Missing or unexpected measurements in {name}")
        environments[name] = current["environment"]
        if not images:
            images = current
        else:
            for field in ("pixels", "png_bytes", "suite_version", "per_group"):
                if current[field] != images[field]:
                    raise ValueError(f"Inconsistent {field}")
            target, addition = dict(tables(images)), dict(tables(current))
            if target.keys() != addition.keys():
                raise ValueError(f"Missing image groups in {name}")
            for key, rows in target.items():
                rows.update(addition[key])
        with (folders[name] / "trials.csv").open(encoding="utf-8", newline="") as f:
            rows = list(csv.DictReader(f))
        wanted = count * len(modes - {"jpeg-q75"}) + (opaque if "jpeg-q75" in modes else 0)
        if len(rows) != wanted:
            raise ValueError(f"Incomplete trial log in {name}")
        check_trials(rows, modes, digest)
        trials.extend(rows)

    # Frontiers from individual jobs are not comparable. Recompute them
    # once using the unrounded summaries of all participating modes.
    for _, rows in tables(images):
        mark_frontier(rows)
    images["environment"] = environments
    write_tables(images, archive, dest)
    save(dest / "images.json", images)
    save(dest / "archive.json", archive)
    save(dest / "jobs.json", metadata)
    with (dest / "trials.csv").open("x", encoding="utf-8", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(trials[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(trials)
    (dest / "SUMMARY.md").write_text(summary(images, archive, metadata, kind), encoding="utf-8", newline="\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    job = actions.add_parser("run")
    job.add_argument("--part", choices=MODES, required=True)
    job.add_argument("--bin", type=Path, required=True)
    gather = actions.add_parser("collect")
    gather.add_argument("--kind", choices=SETS, required=True)
    gather.add_argument("--input", type=Path, required=True)
    for action in (job, gather):
        action.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.action == "run":
        run(args.part, args.bin, args.output)
    else:
        collect(args.kind, args.input, args.output)


if __name__ == "__main__":
    main()
