#!/usr/bin/env python3
"""Join the checked-in QOI runs by cohort and codec, without running any benchmark."""
import argparse
import csv
from decimal import Decimal, InvalidOperation
import io
import json
from pathlib import Path

import menu_scores as menu
from hosted import SETS
from record import LABELS

BASE = Path(__file__).resolve().parents[2] / "benchmark"
PLATFORMS = ("windows", "macos")
LOCAL = ("Core Ultra 7 265 + RTX 5060", "Apple M4")
ORIGINAL = tuple(menu.PLATFORMS[p].base for p in PLATFORMS)
STANDARDS = ("png", "jxl-e1", "jxl-e3", "jxl-e7", "webp-z4")
PRESETS = {"fast": "极致快速", "balanced": "智能均衡", "max": "极致压图"}
VERSIONS = {"1.4": "1.4", "1.6-rc": "[1.6 候选版](2026-12-30-macos-m4-menu/)",
            "1.6-0632995": "[1.6 诊断版](2026-12-30-macos-m4-archive-preview/)"}
TOTALS = dict(menu.TOTALS, opaque=(2127, 820270866, 828360406),
              sample_opaque=(9, 12507685, 13125448))
SCORES = ("size_score", "encode_score", "decode_score")
PACK = ("pack_s", "unpack_s", "pack_ms_per_image", "unpack_ms_per_image",
        "pack_peak_bytes", "unpack_peak_bytes", "verified_files")
FIELDS = ("machine", "output_bytes", "saved_pct", "encode_ms", "decode_ms",
          *SCORES, "front", "rgb_psnr_db", *PACK)


def read(path):
    with (BASE / path).open(encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file))


def images(folder, suite):
    """The hosted 'full' subset is all 13 images, not the local 2,843."""
    data = {}
    for row in read(Path(folder) / "images.csv"):
        key = row["mode"]
        if row["subset"] == "opaque" and key != "jpeg-q75":
            continue
        jpeg = key == "jpeg-q75"
        subset = ("opaque" if suite == "full" else "sample_opaque") if jpeg else suite
        if (row["group"] != "all" or row["subset"] != ("opaque" if jpeg else "full")
                or key in data or menu.totals(row) != TOTALS[subset]):
            raise ValueError(f"Unexpected {folder} image row for {key}")
        data[key] = menu.metrics(key, row)
        if jpeg:
            data[key]["rgb_psnr_db"] = Decimal(row["rgb_psnr_db"])
    if not set((*STANDARDS, "jpeg-q75")) <= data.keys():
        raise ValueError(f"Missing reference format in {folder}")
    return data


def archives(folder, suite):
    count, _, original = TOTALS[suite]
    data = {}
    for row in read(Path(folder) / "archive.csv"):
        key = row["mode"]
        size = int(row["archive_bytes"])
        saved = 100 * (1 - Decimal(size) / original)
        if (key in data or int(row["verified_files"]) != count or size <= 0
                or abs(saved - Decimal(row["saved_pct"])) > Decimal("0.000000001")):
            raise ValueError(f"Unexpected {folder} archive row for {key}")
        item = dict(output_bytes=size, **{k: Decimal(row[k]) for k in PACK})
        for phase in ("pack", "unpack"):
            seconds = item[phase + "_s"]
            if seconds <= 0 or abs(seconds*1000/count - item[phase + "_ms_per_image"]) > Decimal("1e-7"):
                raise ValueError(f"Inconsistent {phase} time for {folder}/{key}")
        data[key] = item
    if data.keys() != PRESETS.keys():
        raise ValueError(f"Incomplete archive in {folder}")
    return data


def join(category, suite, modes, pair, *, version="", machines=LOCAL, run_id=""):
    """Keep a missing platform blank. All comparisons use exactly one input cohort."""
    count, pixels, original = TOTALS[suite]
    labels = {"archive": PRESETS, "menu": menu.LABEL}.get(category, LABELS)
    rows = []
    for key in modes:
        label = labels[key]
        if category == "archive" and key == "max":
            if run_id:
                label = "最高档"
            elif version == "1.4":
                label = "极致优化"
        row = dict(category=category, suite=suite, count=count, pixels=pixels, png_bytes=original,
                   run_id=run_id, archive_version=version, mode=key, label=label,
                   command=menu.COMMAND.get(key, key) if category == "menu" else "")
        for platform, machine, source in zip(PLATFORMS, machines, pair, strict=True):
            if key not in source:
                continue
            item = dict(source[key])
            size = int(item["output_bytes"])
            item.update(machine=machine, output_bytes=size,
                        saved_pct=round(100 * (1 - Decimal(size) / original), 9))
            if category == "menu":
                item.update(zip(SCORES, item["scores"], strict=True))
            row.update({platform + "_" + k: item[k] for k in FIELDS if k in item})
        rows.append(row)
    return rows


def local():
    full, sample = zip(*(menu.load(platform) for platform in PLATFORMS))
    for suite, pair in (("full", full), ("sample", sample)):
        # Both sides have their own FUS1 baseline. Keep the same row order on both.
        keys = [k for k in menu.ORDER if any(k in side for side in pair)]
        keys.sort(key=lambda k: min(side[k]["output_bytes"] for side in pair if k in side))
        yield join("menu", suite, keys, pair)
    refs = tuple(images(folder, "full") for folder in ORIGINAL)
    yield join("reference", "full", STANDARDS, refs)
    yield join("lossy", "opaque", ("jpeg-q75",), refs)
    yield join("archive", "full", PRESETS, tuple(archives(f, "full") for f in ORIGINAL), version="1.4")
    yield join("archive", "sample", PRESETS,
               ({}, archives("2026-12-30-macos-m4-menu", "sample")), version="1.6-rc")
    yield join("archive", "full", PRESETS,
               ({}, archives("2026-12-30-macos-m4-archive-preview", "full")), version="1.6-0632995")


def hosted():
    for folder in sorted(BASE.glob("2026-12-30-github-actions-sample*")):
        paths = [folder / p for p in PLATFORMS]
        jobs = [json.loads((p / "jobs.json").read_text(encoding="utf-8"))["sample"] for p in paths]
        if ([job["system"] for job in jobs] != ["Windows", "Darwin"] or
                any(jobs[0][k] != jobs[1][k] for k in ("run_id", "revision", "tar_sha256"))):
            raise ValueError(f"Different GitHub jobs in {folder}")
        machines = []
        for p in paths:
            summary = (p / "SUMMARY.md").read_text(encoding="utf-8")
            if SETS["sample"][2] not in summary or jobs[0]["revision"] not in summary:
                raise ValueError(f"Unexpected source or input manifest in {p}")
            cpu, = (line.split("|")[2].strip() for line in summary.splitlines() if line.startswith("| sample |"))
            machines.append(cpu)
        pair = tuple(images(p, "sample") for p in paths)
        if pair[0].keys() != pair[1].keys():
            raise ValueError(f"Different candidate sets in {folder}")
        options = dict(machines=machines, run_id=jobs[0]["run_id"])
        keys = [k for k in pair[0] if k != "jpeg-q75"]
        lossless = join("image", "sample", keys, pair, **options)
        jpeg = join("lossy", "sample_opaque", ("jpeg-q75",), pair, **options)
        packed = join("archive", "sample", PRESETS, tuple(archives(p, "sample") for p in paths), **options)
        yield folder.name, lossless, jpeg, packed


def csv_table(rows):
    out = io.StringIO()
    fields = [k for k in rows[0] if not k.startswith(("windows_", "macos_"))]
    fields += [platform + "_" + k for platform in PLATFORMS for k in FIELDS]
    writer = csv.DictWriter(out, fields, lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
    return out.getvalue()


def cells(row, platform):
    p = platform + "_"
    if p + "output_bytes" not in row:
        return ["—"] * 3
    size = f"{row[p+'output_bytes']/2**20:,.2f} · {row[p+'saved_pct']:.2f}%"
    if row["category"] == "archive":
        timing = f"{row[p+'pack_ms_per_image']:.3f} / {row[p+'unpack_ms_per_image']:.3f}"
        return [size, timing, f"{row[p+'pack_s']:.3f} / {row[p+'unpack_s']:.3f}"]
    timing = f"{row[p+'encode_ms']:.3f} / {row[p+'decode_ms']:.3f}"
    score = "—"
    if row["category"] == "menu":
        score = ("◆ " if row.get(p+"front") else "") + " / ".join(str(row[p+k]) for k in SCORES)
    return [size, timing, score]


def gpu_archive_summary():
    folder = "2026-12-31-macos-m4-metal"
    row, = (r for r in read(f"{folder}/comparison.csv")
            if (r["format"], r["schedule"], r["preset"]) == ("GSA1", "tuned", "default"))
    metal = Decimal(row["metal_encode"]) + Decimal(row["metal_decode"])
    cuda = Decimal(row["cuda_encode"]) + Decimal(row["cuda_decode"])
    delta = Decimal(row["byte_delta_pct"])
    return (f"2026-12-31 · [GSC1 和 GSA1 双端实测]({folder}/README.zh-CN.md) · "
            f"[Metal 与 CUDA 对照 CSV]({folder}/comparison.csv) · "
            "[Windows 原始报告](2026-12-31-windows-x64-cuda/)。"
            f"默认档归档打包和解包合计，Apple M4 用 {metal:.2f} 秒，RTX 5060 用 {cuda:.2f} 秒，"
            f"M4 归档体积变化为 {delta:+.2f}%。单图、逐次启动和相同选块策略的结果单列。"
            "下表保留 12 月 30 日的原始口径。")


def markdown(groups, cloud):
    lines = [
        "# Mica · Windows 与 Mac 基准合表", "",
        "[分列 CSV](summary.csv) · [历次报告](README.md) · [716 张透明图](2026-12-30-comparison.md)"
        " · [CPU、Intel 核显与 NVIDIA 同机对照](2026-12-30-windows-gpu/README.zh-CN.md)", "",
        gpu_archive_summary(), "",
        "2026-12-30 · [Windows x64](2026-12-30-windows-x64-rtx5060/README.zh-CN.md) 使用 Core Ultra 7 265 与 RTX 5060。"
        "[Mac](2026-12-30-macos-m4/README.zh-CN.md) 使用 Apple M4。全量 2,843 张 PNG 共 1,076.56 MiB，"
        "抽样每组取一张，共 13 张、12.67 MiB。节省比例按该行输入的 PNG 字节数计算。", "",
        "单图列出总 MiB、节省比例和平均每张编码 / 解码毫秒数。**分数**依次为省空间 / 压缩 / 打开，"
        "各自以本机同组 FUS1 为 100，越高越好。**◆** 标记本机全量 SHC 档位的帕累托前沿。"
        "跨机器请比较字节和耗时。— 表示该组未测或不适用。", "",
        "| 方案 | Windows MiB · 节省 | 编 / 解 ms | Windows 分数 | Mac MiB · 节省 | 编 / 解 ms | Mac 分数 |",
        "|---|---:|---:|---:|---:|---:|---:|",
    ]
    for group in groups:
        first = group[0]
        kind, n = first["category"], first["count"]
        if kind == "menu":
            counts = [sum(p+"_output_bytes" in r for r in group) for p in PLATFORMS]
            if n == 13:
                counts = [f"{x-1} 档 + 基准" for x in counts]
            else:
                counts = [f"{x} 档" for x in counts]
            lines.append(f"| **SHC · {n:,} 张** | **{counts[0]}** | | | **{counts[1]}** | | |")
        elif kind == "archive":
            title = VERSIONS[first["archive_version"]]
            cols = "整包 MiB · 节省 | 打包 / 解包 ms/张 | 整包耗时 s"
            lines.append(f"| **归档 {title} · {n:,} 张** | {cols} | {cols} |")
        else:
            title = "独立无损" if kind == "reference" else "有损 · 不透明"
            lines.append(f"| **{title} · {n:,} 张** | | | | | | |")
        for row in group:
            values = [row["label"], *cells(row, "windows"), *cells(row, "macos")]
            lines.append("| " + " | ".join(values) + " |")
    lines.extend(["",
        "- 单图只还原像素，归档还原原文件，打包 / 解包计入启动与读写。独立格式、整包和云端测试都不参与菜单评分。",
        "- [Windows 评分](2026-12-30-windows-x64-rtx5060/menu.md)和 [Mac 评分](2026-12-30-macos-m4/menu.md)合并首轮与补测。"
        "双路选优和 GPU 训练沿用历史实测，未按发布前的策略和缓存改动重新计时。"
        "每项分数按同组 FUS1 实测值 ÷ 当前值 × 100 四舍五入，最低 1 分。",
        "- [Windows 抽样四档](2026-12-30-windows-gpu/nvidia.csv)逐图预热后取三次中位数再平均。"
        "[同组 FUS1](2026-12-30-windows-x64-menu/fusion-reference.csv) 和 [Mac 抽样](2026-12-30-macos-m4/menu-extra.csv) 各测一轮，未预热。",
        "- Mac 1.6 全量诊断用 `0632995`，部分计时与其他任务重叠，早于双路和训练改动。请与 1.4 及 13 张候选版分开解读。", "",
        "## GitHub Actions · 13 张抽样 · 仅 CPU", "",
        "每端另取 9 张不透明 PNG 做有损 JPEG 对照。归档节省依次为快速 / 均衡 / 最高档。"
        "每次运行独立记录，CSV 按 `run_id` 分组。", "",
        "| 运行 | Windows · 无损档数 | Windows 归档节省 | Mac · 无损档数 | Mac 归档节省 |",
        "|---|---|---:|---|---:|",
    ])
    for folder, images, _, packed in cloud:
        run = images[0]["run_id"]
        values = [f"[{run}](https://github.com/TianQijia/Mica/actions/runs/{run}) · [报告]({folder}/)"]
        for p in PLATFORMS:
            machine = images[0][p+"_machine"].removesuffix(" 64-Core Processor").replace(
                "INTEL(R) XEON(R) PLATINUM", "Intel Xeon Platinum")
            values.append(f"[{machine}]({folder}/{p}/SUMMARY.md) · {len(images)} 档")
            values.append(" / ".join(f"{row[p+'_saved_pct']:.2f}%" for row in packed))
        lines.append("| " + " | ".join(values) + " |")
    lines.extend(["", "用 `python3 -B scripts/benchmarks/summary.py --check` 核对合表。"
                  "去掉 `--check` 可从仓库内的记录重新生成 Markdown 和 CSV。", ""])
    return "\n".join(lines)


def render():
    groups, cloud = list(local()), list(hosted())
    rows = [row for group in groups for row in group]
    rows.extend(row for run in cloud for group in run[1:] for row in group)
    return {BASE/"summary.md": markdown(groups, cloud), BASE/"summary.csv": csv_table(rows)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check both files without writing")
    args = parser.parse_args()
    try:
        for path, result in render().items():
            if not args.check:
                path.write_text(result, encoding="utf-8", newline="\n")
            elif not path.exists() or path.read_text(encoding="utf-8") != result:
                parser.error(f"Run python3 -B scripts/benchmarks/summary.py to refresh {path.name}")
    except (OSError, InvalidOperation, KeyError, ValueError, TypeError) as error:
        parser.error(str(error))
