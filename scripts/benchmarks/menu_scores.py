#!/usr/bin/env python3
"""Build the shared Studio / Archive scores and their measurement table."""
import argparse
import csv
from decimal import Decimal, InvalidOperation, ROUND_HALF_UP
import io
import json
from pathlib import Path
from hosted import SETS
from record import LABELS, mark_frontier

ROOT = Path(__file__).resolve().parents[2]
DATA = ROOT / "benchmark/2026-12-30-macos-m4"
TARGET = ROOT / "src/image/native/scores.hpp"
EXTRA = DATA / "menu-extra.csv"
# These are SHC worker keys. Standalone JPEG XL and WebP have different overhead.
ORDER = """metal cpu chroma dense context fastmetal fastcpu turbo fitted prism pro
           fusion dict quick quality light archive metalfit vivid hue speed
           jxl1 jxl jxl7 webp""".split()
# A full --menu sample also contains the 19 full-corpus modes. It must never
# silently replace a missing batch of 2,843-image measurements.
SAMPLE_ONLY = {"dense", "context", "fastmetal", "fastcpu", "metal", "cpu"}
REQUIRED = {"full": set(ORDER) - SAMPLE_ONLY, "sample": SAMPLE_ONLY | {"fusion"}}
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
        raise ValueError("Duplicate key in M4 benchmark report")
    return data


def supplement(paths):
    """Keep historical measurements untouched and reject mismatched QOI inputs."""
    groups = {name: {} for name in TOTALS}
    for path in paths:
        data = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_object)
        name = "full" if data["per_group"] is None else "sample"
        if (data["per_group"] not in (None, 1) or data["manifest_sha256"] != SETS[name][2]
                or data["runs"] != 1 or data["warmup"] is not False
                or not isinstance(data["comparison"], dict) or not data["comparison"]
                or totals(data) != TOTALS[name] or data["environment"]["chip"] != "Apple M4"):
            raise ValueError(f"Unexpected machine, manifest or measurement protocol in {path}")
        for key, row in data["comparison"].items():
            if key not in ORDER or totals(row) != TOTALS[name] or key in groups[name]:
                raise ValueError(f"Unexpected, duplicate or incomplete measurements for {key}")
            metrics(key, row)
            groups[name][key] = row
    out = io.StringIO()
    writer = csv.writer(out, lineterminator="\n")
    writer.writerow(["subset", "group", "mode", "images", "pixels", "png_bytes", *METRICS])
    for name, group in groups.items():
        for key, row in sorted(group.items()):
            if name == "sample" and key not in REQUIRED["sample"]:
                continue
            writer.writerow([name, "all", key, *TOTALS[name], int(row["output_bytes"]),
                             round(row["encode_ms"], 9), round(row["decode_ms"], 9)])
    return out.getvalue()


def load(extra=None):
    groups = {name: {} for name in TOTALS}
    if extra is None:
        extra = EXTRA.read_text(encoding="utf-8")
    base = (DATA / "images.csv").read_text(encoding="utf-8")
    for historical, source in ((True, base), (False, extra)):
        for row in csv.DictReader(io.StringIO(source)):
            name, key = row["subset"], row["mode"]
            if historical and (name == "opaque" or key not in ORDER):
                continue
            if (row["group"] != "all" or name not in groups or key not in REQUIRED[name]
                    or key in groups[name] or totals(row) != TOTALS[name]):
                raise ValueError(f"Inconsistent or duplicate {name} measurement for {key}")
            groups[name][key] = metrics(key, row)
    for name, required in REQUIRED.items():
        missing = required - groups[name].keys()
        if missing:
            raise ValueError(f"Missing {name} measurements for {', '.join(sorted(missing))}")
    full, sample = groups["full"], groups["sample"]
    mark_frontier(full)
    for group in (full, sample):
        for row in group.values():
            row["scores"] = [max(1, int((100*group["fusion"][k]/row[k]).to_integral_value(rounding=ROUND_HALF_UP)))
                             for k in METRICS]
    return full, sample


def header(full, sample):
    lines = ["#pragma once", '#include "modes.hpp"', "",
             "// Generated by scripts/benchmarks/menu_scores.py from the M4 QOI measurements.",
             "namespace shscores {", "struct Score {const char* key; int points[3]; bool front,sample;};",
             "inline constexpr Score table[]={"]
    for key in ORDER:
        row = full[key] if key in full else sample[key]
        points = ",".join(map(str, row["scores"]))
        front = str(row.get("front", False)).lower()
        lines.append(f'    {{"{key}",{{{points}}},{front},{str(key not in full).lower()}}},')
    lines.extend(["};", "inline constexpr int count=std::size(table);", "static_assert(count==shmode::Auto);",
                  "static_assert([]{", "    for(int i=0;i<count;++i)if(shmode::parse(table[i].key)!=i)return false;",
                  "    return true;", "}());", "}", ""])
    return "\n".join(lines)


def markdown(full, sample):
    lines = ["# Mica 单图无损实测 · Apple M4", "",
             "macOS 26.5.2 · 32 GiB · QOI Benchmark Suite · 单轮 · 平均每张耗时", "",
             "Studio 与 Archive 共用 25 个固定选项的参考分。自动选优随图片变化，不设固定分。"
             "体积包含 SHC 封装、校验和透明度，计时只含内存编解码。整包还需保存原文件还原数据。", "",
             "[三档归档与 25 个选项的同场抽样](../2026-12-30-macos-m4-menu/) · [原始全量对照](README.zh-CN.md)", "",
             "## 智能均衡候选 · 2,843 张", "",
             "按平均编码与解码合计耗时排序，单位为毫秒。两端都在本机抽样计时。HUE1 和 VIV1 用 GPU 训练，其余四项只用 CPU。", "",
             "| 编码 | 编码 ms | 解码 ms | 合计 ms |",
             "|---|---:|---:|---:|"]
    def elapsed(key):
        return full[key]["encode_ms"] + full[key]["decode_ms"]
    for key in sorted(("speed", "fusion", "dict", "hue", "vivid", "turbo"), key=elapsed):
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
    lines.extend(["", "## 测量与复现", "",
                  "全量数据由 [1.1.0 原始单图表](images.csv) 的 9 个 SHC 档和 [1.2.0 候选版补测](menu-extra.csv) 组成。"
                  "全量补测使用 50893d0 的编码器，每张均回读核对，含全透明处的 RGB。"
                  "独立 JPEG XL、WebP 的成绩只在[原始报告](README.zh-CN.md)中对照，菜单使用实际 JXL1、WBP1 码流。", "",
                  "每项得分为同组 FUS1 的实测值除以当前项实测值，乘 100 后四舍五入，最低为 1。"
                  "例如 SPD1 输出比 FUS1 小约 0.39%，两者的省空间分取整后同为 100。"
                  "不同批次的系统负载可能影响小幅时间差。", "",
                  "参见[补测命令与输入校验](../../docs/BENCHMARK.md#menu-scores)。"
                  "用 `python3 -B scripts/benchmarks/menu_scores.py --check` 核对本表和两端共用的分数。", ""])
    return "\n".join(lines)


def render(reports=None):
    """Validate and render every output before opening any destination for writing."""
    extra = supplement(reports) if reports else None
    measurements = load(extra)
    outputs = {EXTRA: extra} if extra is not None else {}
    outputs[TARGET] = header(*measurements)
    outputs[DATA/"menu.md"] = markdown(*measurements)
    return outputs


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--check", action="store_true")
    action.add_argument("--from-reports", nargs="+", type=Path, help="rebuild menu-extra.csv from M4 worker JSON")
    args = parser.parse_args()
    try:
        outputs = render(args.from_reports)
    except (OSError, KeyError, ValueError, TypeError, InvalidOperation) as error:
        parser.error(str(error))
    for path, result in outputs.items():
        if args.check:
            if result != path.read_text(encoding="utf-8"):
                raise SystemExit(f"Run python3 -B scripts/benchmarks/menu_scores.py to refresh {path.name}")
        else:
            path.write_text(result, encoding="utf-8", newline="\n")
