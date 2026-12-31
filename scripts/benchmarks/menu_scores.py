#!/usr/bin/env python3
"""Generate each platform's Studio and Archive menu from that machine's QOI runs."""
import argparse
import csv
from dataclasses import dataclass
from decimal import Decimal, InvalidOperation, ROUND_HALF_UP
import io
import json
from pathlib import Path
from statistics import fmean, median
from hosted import SETS, check_trials
from record import LABELS, mark_frontier

ROOT = Path(__file__).resolve().parents[2]
TARGET = ROOT / "src/engine/image/services/scores.hpp"
RUNS = ROOT / "benchmark"


@dataclass(frozen=True)
class Reference:
    chip: str
    arch: str
    label: str
    description: str
    original: str
    prefix: str

    @property
    def base(self):
        return RUNS / self.original

    @property
    def extra(self):
        return self.base / "menu-extra.csv"

    @property
    def sample(self):
        return RUNS / (self.prefix + "-menu")

PLATFORMS = {
    "windows": Reference("Intel(R) Core(TM) Ultra 7 265", "AMD64", "Windows x64",
                         "Windows 11 · Core Ultra 7 265 · GeForce RTX 5060",
                         "2026-12-30-windows-x64-rtx5060", "2026-12-30-windows-x64"),
    "macos": Reference("Apple M4", "arm64", "Apple M4", "macOS 26.5.2 · Apple M4",
                       "2026-12-30-macos-m4", "2026-12-30-macos-m4"),
}


# These are SHC worker keys. Standalone JPEG XL and WebP have different overhead.
ORDER = """metal cpu chroma dense context fastmetal fastcpu turbo fitted prism pro
           fusion dict quick quality light archive metalfit vivid hue speed
           jxl1 jxl jxl7 webp""".split()
# A full --menu sample also contains the 19 full-corpus modes. It must never
# silently replace a missing batch of 2,843-image measurements.
SAMPLE_ONLY = {"dense", "context", "fastmetal", "fastcpu", "metal", "cpu"}
REQUIRED = {"full": set(ORDER) - SAMPLE_ONLY, "sample": SAMPLE_ONLY | {"fusion"}}
ORIGINAL = {"turbo", "chroma", "quick", "quality", "light", "archive", "metalfit", "vivid", "hue"}
# Both platforms retain complete historical measurements. On Windows only
# add the CPU baseline pair and the missing SHC wrappers on the M4 frontier.
WINDOWS = {"full": ORIGINAL | {"speed", "fusion", "jxl1", "jxl", "webp"},
           "sample": {"cpu", "metal", "fastcpu", "fastmetal", "fusion"}}
COHORTS = {"macos": REQUIRED, "windows": WINDOWS}
METRICS = ("output_bytes", "encode_ms", "decode_ms")
TOTALS = {"full": (2843, 1278278638, 1128850607), "sample": (13, 13303577, 13280833)}
LABEL = dict(LABELS, webp="WebP z4 · WBP1", archive="双路选优", light="QCH1 快速", quick="QCH1 均衡", quality="QCH1 精细")
COMMAND = {"metal": "gpu", "fastmetal": "fastgpu", "metalfit": "gpufit"}


def totals(row):
    return tuple(Decimal(str(row[k])) for k in ("images", "pixels", "png_bytes"))


def metrics(key, row):
    record = {k: Decimal(str(row[k])) for k in METRICS}
    size = record["output_bytes"]
    if any(not n.is_finite() or n <= 0 for n in record.values()) or size != size.to_integral_value():
        raise ValueError(f"Invalid measurement for {key}")
    return record


def unique_object(pairs):
    # The default JSON decoder silently keeps the last occurrence of a mode.
    data = dict(pairs)
    if len(data) != len(pairs):
        raise ValueError("Duplicate key in benchmark report")
    return data


def windows_sample():
    """Reuse the four paired CPU/GPU modes and the exact same 13 FUS1 images."""
    modes = WINDOWS["sample"] - {"fusion"}
    reference = PLATFORMS["windows"].sample / "fusion-reference.csv"
    paired = RUNS / "2026-12-30-windows-gpu/nvidia.csv"
    with reference.open(encoding="utf-8", newline="") as stream:
        baseline = list(csv.DictReader(stream))
    with paired.open(encoding="utf-8", newline="") as stream:
        trials = [r for r in csv.DictReader(stream) if r["mode"] in modes]
    digest = SETS["sample"][2]
    check_trials(baseline, {"fusion"}, digest)
    for index in ("1", "2", "3"):
        batch = [dict(r, run="1") for r in trials if r["run"] == index]
        check_trials(batch, modes, digest)
    if len(trials) != 3*len(baseline)*len(modes):
        raise ValueError("Unexpected Windows sample count")
    reference_paths = {r["path"]: r for r in baseline}
    if (len(reference_paths), sum(int(r["width"])*int(r["height"]) for r in baseline),
            sum(int(r["png_bytes"]) for r in baseline)) != TOTALS["sample"]:
        raise ValueError("Invalid Windows FUS1 input")
    results = {}
    for mode in WINDOWS["sample"]:
        groups = {path: [] for path in reference_paths}
        for row in baseline + trials:
            if row["mode"] != mode:
                continue
            source = reference_paths[row["path"]]
            if any(source[k] != row[k] for k in ("group", "channels", "width", "height")):
                raise ValueError("Mismatched Windows sample")
            groups[row["path"]].append(row)
        sizes = [{int(r["output_bytes"]) for r in rows} for rows in groups.values()]
        if any(len(values) != 1 for values in sizes):
            raise ValueError(f"Unstable output size for {mode}")
        results[mode] = dict(output_bytes=sum(next(iter(values)) for values in sizes))
        for phase in ("encode", "decode"):
            timings = (median(int(r[phase + "_ns"]) for r in rows) for rows in groups.values())
            results[mode][phase + "_ms"] = round(fmean(timings)/1e6, 9)
    return results


def supplement(paths, platform):
    """Keep historical measurements untouched and reject mismatched QOI inputs."""
    groups = {name: {} for name in TOTALS}
    ref = PLATFORMS[platform]
    for path in paths:
        data = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_object)
        name = "full" if data["per_group"] is None else "sample"
        env = data["environment"]
        if (data["per_group"] not in (None, 1) or data["manifest_sha256"] != SETS[name][2]
                or data["runs"] != 1 or data["warmup"] is not False
                or not isinstance(data["comparison"], dict) or not data["comparison"]
                or totals(data) != TOTALS[name] or env["chip"] != ref.chip
                or env["machine"] != ref.arch or not env.get(platform)
                or (platform == "windows" and (name == "sample" or env.get("gpu_selector") != "cpu"))):
            raise ValueError(f"Unexpected machine, manifest or measurement protocol in {path}")
        for key, row in data["comparison"].items():
            if key not in ORDER or totals(row) != TOTALS[name] or key in groups[name]:
                raise ValueError(f"Unexpected, duplicate or incomplete measurements for {key}")
            metrics(key, row)
            groups[name][key] = row
    required = COHORTS[platform]
    if set(groups["full"]) != required["full"] - ORIGINAL:
        raise ValueError(f"Incomplete supplementary modes for {ref.label}")
    if platform == "windows":
        groups["sample"] = windows_sample()
    elif set(groups["sample"]) != set(ORDER):
        raise ValueError("Expected the complete M4 menu sample")
    out = io.StringIO()
    writer = csv.writer(out, lineterminator="\n")
    writer.writerow(["subset", "group", "mode", "images", "pixels", "png_bytes", *METRICS])
    for name, group in groups.items():
        for key, row in sorted(group.items()):
            if name == "sample" and key not in required["sample"]:
                continue
            writer.writerow([name, "all", key, *TOTALS[name], int(row["output_bytes"]),
                             round(row["encode_ms"], 9), round(row["decode_ms"], 9)])
    return out.getvalue()


def source_rows(path, expected, size="full"):
    """Read the per-platform summary. Exclude independent formats and JPEG controls."""
    rows = {}
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            key = row["mode"]
            if row["subset"] != "full" or key not in ORDER:
                continue
            if row["group"] != "all" or totals(row) != TOTALS[size] or key in rows:
                raise ValueError(f"Invalid or duplicate {key} in {path}")
            rows[key] = metrics(key, row)
    if set(rows) != expected:
        raise ValueError(f"Unexpected modes in {path}: {sorted(set(rows) ^ expected)}")
    return rows


def load(platform, extra=None):
    ref = PLATFORMS[platform]
    required = COHORTS[platform]
    full = source_rows(ref.base / "images.csv", ORIGINAL)
    if platform == "windows":
        measured = {key: metrics(key, row) for key, row in windows_sample().items()}
    else:
        measured = source_rows(ref.sample / "images.csv", set(ORDER), "sample")
    sample = {}
    if extra is None:
        extra = ref.extra.read_text(encoding="utf-8")
    for row in csv.DictReader(io.StringIO(extra)):
        name, key = row["subset"], row["mode"]
        if name not in TOTALS or row["group"] != "all" or totals(row) != TOTALS[name]:
            raise ValueError(f"Invalid {name} measurements for {key}")
        target = sample if name == "sample" else full
        if key in target or key not in required[name]:
            raise ValueError(f"Unexpected or duplicate {name} measurement for {key}")
        target[key] = metrics(key, row)
        if name == "sample" and target[key] != measured[key]:
            raise ValueError(f"Sample does not match {ref.label} for {key}")
    if set(full) != required["full"] or set(sample) != required["sample"]:
        raise ValueError(f"Incomplete measurements for {ref.label}")
    mark_frontier(full)
    for group in (full, sample):
        for row in group.values():
            row["scores"] = [max(1, int((100*group["fusion"][k]/row[k]).to_integral_value(rounding=ROUND_HALF_UP)))
                             for k in METRICS]
    return full, sample


def entries(full, sample):
    for key in ORDER:
        row = full.get(key) or sample.get(key)
        if row is None:
            # All measured scores are >= 1. Zero means there is no score.
            yield f'    {{"{key}",{{0,0,0}},false,false}},'
            continue
        points = ",".join(map(str, row["scores"]))
        front = str(row.get("front", False)).lower()
        yield f'    {{"{key}",{{{points}}},{front},{str(key not in full).lower()}}},'


def header(results):
    lines = ["#pragma once", '#include "modes.hpp"', "",
             "// Generated by scripts/benchmarks/menu_scores.py. Do not mix machines.",
             "namespace shscores {", "struct Score {const char* key; int points[3]; bool front,sample;};",
             "// Zero is reserved for options without a complete measurement.",
             "inline constexpr Score table[]={",
             "#ifdef _WIN32", "    // Windows x64, shared by both Windows builds and all adapters.",
             *entries(*results["windows"]),
             "#else", "    // Apple M4.",
             *entries(*results["macos"]), "#endif"]
    lines.extend(["};", "inline constexpr int count=std::size(table);", "static_assert(count==shmode::Auto);",
                  "static_assert([]{", "    for(int i=0;i<count;++i)if(shmode::parse(table[i].key)!=i)return false;",
                  "    return true;", "}());", "}", ""])
    return "\n".join(lines)


def markdown(ref, full, sample):
    skipped = [LABEL[k] for k in ORDER if k not in full and k not in sample]
    lines = [f"# Mica 单图无损实测 · {ref.label}", "",
             f"{ref.description} · 32 GiB · QOI Benchmark Suite · 平均每张耗时", "",
             "本平台的 Studio 与 Archive 共用参考分。自动选优随图片变化，不设固定分。"
             "体积包含 SHC 封装、校验和透明度，计时只含内存编解码。整包还需保存原文件还原数据。", "",
             f"[双端合表](../summary.md) · [原始全量对照](README.zh-CN.md) · [补测记录](../{ref.sample.name}/)", ""]
    if skipped:
        lines += ["Windows x86、x64 和不同显卡共用这份 Windows x64 参考分。"
                  f"{'、'.join(skipped)} 缺少符合本机口径的完整结果，在菜单中用 — 表示。", ""]
    lines += ["## 智能均衡候选 · 2,843 张", "",
              "仅列出已有全量数据的候选，按平均编解码合计耗时排序。实际打包时会在当前机器上抽样计时。"
              "HUE1 和 VIV1 使用 GPU 训练，CPU 模式会跳过这两项。", "",
              "| 编码 | 编码 ms | 解码 ms | 合计 ms |", "|---|---:|---:|---:|"]
    def elapsed(key):
        return full[key]["encode_ms"] + full[key]["decode_ms"]
    candidates = ("speed", "fusion", "dict", "hue", "vivid", "turbo")
    for key in sorted((k for k in candidates if k in full), key=elapsed):
        row = full[key]
        lines.append(f"| {LABEL[key]} | {row['encode_ms']:.2f} | {row['decode_ms']:.2f} | **{elapsed(key):.2f}** |")
    lines.extend(["", f"## 全量实测 · 2,843 张 PNG · {len(full)} 个选项", "",
             "原图共 1,076.56 MiB。◆ 表示没有其他全量档位能在体积、编码时间、解码时间三项上全部不差且至少一项更好。"
             "前沿按未取整的实测值计算，所有分数越高越好。", ""])
    for name, group in (("full", full), ("sample", sample)):
        if name == "sample":
            lines.extend(["", "## 抽样补测 · 13 张 PNG", "",
                          "每组取第一张合格图片。带 * 的选项仅有抽样参考分，不参与全量前沿。此处另列同组 FUS1 基准。", ""])
        lines.extend(["| 方案 | 命令 | 比原图节省 | 总计 MiB | 编码 ms | 解码 ms | 省空间 / 压缩 / 打开 |",
                      "|---|---|---:|---:|---:|---:|---:|"])
        for key, row in sorted(group.items(), key=lambda item: item[1]["output_bytes"]):
            if name == "sample" and key in full and key != "fusion":
                continue
            title = LABEL[key]
            if key in ("turbo", "speed"):
                title = f"**{title}**"
            prefix = "◆ " if row.get("front") else ("\\* " if key not in full else "")
            size = row["output_bytes"]
            saved = 100*(1-size/TOTALS[name][2])
            scores = " / ".join(map(str, row["scores"]))
            lines.append(f"| {prefix}{title} | `{COMMAND.get(key, key)}` | {saved:.2f}% | {size/2**20:,.2f} | "
                         f"{row['encode_ms']:.2f} | {row['decode_ms']:.2f} | {scores} |")
    if ref == PLATFORMS["windows"]:
        lines += ["", "PYM1 和 PYF1 沿用[同机对照](../2026-12-30-windows-gpu/README.zh-CN.md)，"
                  "每图预热后取三轮中位数。FUS1 基准取自[同一批 13 张图的单轮记录]"
                  f"(../{ref.sample.name}/fusion-reference.csv)，未预热。不同轮次的时间比只供参考。"]
    lines.extend(["", "## 测量与复现", "",
                  f"全量成绩来自[原始表](images.csv)的 9 个 SHC 档和[补测表](menu-extra.csv)的 {len(full)-9} 个全量档，"
                  "每项单轮。补测的全量编码器版本为 `50893d0`。逐张回读核对，含全透明处的 RGB。"
                  "菜单仅计入实际 JXL1、WBP1 码流。独立格式另见[原始报告](README.zh-CN.md)。", "",
                  "双路选优与 GPU 训练档沿用历史实测。发布前改进了双路比较策略、显卡拟合和行缓存，"
                  "参考值未针对这些改动重新计时。", "",
                  "每项得分为同组 FUS1 的实测值除以当前项实测值，乘 100 后四舍五入，最低为 1。"
                  "例如 SPD1 输出比 FUS1 小约 0.39%，两者的省空间分取整后同为 100。"
                  "不同批次的系统负载可能影响小幅时间差。", "",
                  "参见[补测命令与输入校验](../../docs/BENCHMARK.md#menu-scores)。"
                  "用 `python3 -B scripts/benchmarks/menu_scores.py --check` 核对两端独立的分数与前沿。", ""])
    return "\n".join(lines)


def render(reports=None, platform="macos"):
    """Validate and render every output before opening any destination for writing."""
    extra = supplement(reports, platform) if reports else None
    results = {key: load(key, extra if key == platform else None) for key in PLATFORMS}
    outputs = {PLATFORMS[platform].extra: extra} if extra is not None else {}
    outputs[TARGET] = header(results)
    for key, ref in PLATFORMS.items():
        outputs[ref.base/"menu.md"] = markdown(ref, *results[key])
    return outputs


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--check", action="store_true")
    action.add_argument("--from-reports", nargs="+", type=Path, help="rebuild menu-extra.csv from local worker JSON")
    parser.add_argument("--platform", choices=PLATFORMS, default="macos",
                        help="select the source of --from-reports. Both platforms are always checked.")
    args = parser.parse_args()
    try:
        outputs = render(args.from_reports, args.platform)
    except (OSError, KeyError, ValueError, TypeError, InvalidOperation) as error:
        parser.error(str(error))
    for path, result in outputs.items():
        if args.check:
            if result != path.read_text(encoding="utf-8"):
                raise SystemExit(f"Run python3 -B scripts/benchmarks/menu_scores.py to refresh {path.name}")
        else:
            path.write_text(result, encoding="utf-8", newline="\n")
