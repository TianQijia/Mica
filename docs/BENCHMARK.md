# Benchmarking Mica · Mica 基准测试

[Build · 构建](BUILD.md) · [Architecture · 架构](ARCHITECTURE.md) · [中文](#中文)

## QOI Benchmark Suite

The default image corpus is the [QOI Benchmark Suite](https://qoiformat.org/benchmark/). The [public tar](https://qoiformat.org/benchmark/qoi_benchmark_suite.tar) is 1,147,070,464 bytes. It contains 2,848 PNGs in 13 groups, plus directories and other files. Keep one local copy for repeat runs. The scripts read regular PNG members directly and never execute files from the suite.

默认使用 [QOI 官方基准集](https://qoiformat.org/benchmark/)，原始包 1,147,070,464 字节。包内 13 组共有 2,848 张 PNG，另有目录和说明等条目。第一次下载后可以保留一份原始包，换机时先核对 SHA-256。脚本只读取常规 PNG 文件，无需手动解压。

~~~sh
mkdir -p build/benchmarks
tarball=build/benchmarks/qoi_benchmark_suite.tar
test -f "$tarball" || curl --fail --location --retry 3 https://qoiformat.org/benchmark/qoi_benchmark_suite.tar -o "$tarball"
echo "00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d  $tarball" | shasum -a 256 -c -
~~~

After `make build`, start with the first eligible image by path in each group. For a complete pass, replace `--per-group 1` with `--all`. Use new output filenames for each run. Add `--warmup --runs 5` when comparing small differences.

执行 `make build` 后，先测每组按路径排序的第一张合格图片。将 `--per-group 1` 换成 `--all` 可测全部合格图片。每次使用新的结果文件名。要比较细小差异，可追加 `--warmup --runs 5`。

~~~sh
python3 -B scripts/benchmark_qoi.py --per-group 1 --modes auto fusion jxl1 jxl jxl7 webp --csv build/benchmarks/cli.csv
python3 -B scripts/benchmark-archive.py --per-group 1 --modes fast balanced max --budget 60 --json build/benchmarks/archive.json
~~~

- **Selection** · The single-image CLI skips one 16-bit file and three files with an invalid ending or checksum. Including WebP also skips one image over 16,383 pixels on a side. The archive comparison uses this same 2,843-image intersection. A manifest hashes one UTF-8 line per image, `path<TAB>byte_count<TAB>sha256<LF>`, sorted by path.
- **Timing** · CLI times include process startup, I/O and PNG output. The separate archive script times one complete SHPACK per mode and checks each restored path and SHA-256 outside the timers. Size includes the index and footer. Bits per pixel (bpp) are eight times total output bytes divided by total source pixels. Zero-order byte entropy H₀ is `−Σ pᵢ log₂ pᵢ` in bits per byte and describes the output byte distribution.
- **样本** · 单图命令行排除 1 张 16 位 PNG 和 3 张结尾或校验异常的 PNG。加入 WebP 后再排除 1 张单边超过 16,383 像素的图。归档也用这 2,843 张的交集。清单按路径排序，每行含路径、长度和 SHA-256，以制表符分隔，UTF-8 编码、LF 换行。
- **计量** · 单图命令行计时包含进程启动、读写和 PNG 输出。归档按模式分别生成一个完整 SHPACK，包体计入索引和包尾。在计时外逐文件复核还原路径与 SHA-256。每像素位数 bpp 等于总输出字节数乘 8 再除以总像素数。零阶字节熵 H₀ 的单位是比特/字节，描述成品中字节的分布。

## English

This is a suggested manual protocol for performance claims. [The test suite](../scripts/test.sh) checks correctness on generated files. A passing test or CI run gives no speed or size guarantee. Run `make build` and `make test` first. The shared [example](#example) checks the measurement setup. Its synthetic pattern is too simple to rank codecs.

### Prepare a fair comparison

1. **Freeze the corpus.** Record the source, license, file count, byte count, dimensions and a hash of a sorted path, length and SHA-256 manifest. Separate color illustrations, photos, line art, alpha images, already-compressed files, mixed trees and deliberate cross-image reuse. Use only redistributable samples in public reports.
2. **Hold out test data.** Group duplicates, resizes, crops, panels and composites with their source before splitting training, tuning and final test data. Freeze settings before scoring. Include per-image fitting and dictionary building in encode time, all required side data in output size and any shared model or decoder size in a separate column.
3. **Compare equivalent outputs.** For SHC and lossless PNG, WebP or JPEG XL, start from the same decoded pixels, use matching alpha handling and verify every channel. For SHPACK, ZIP or 7z use the same included file tree and report any differences in metadata preservation. Keep image and archive results separate.
4. **Fix conditions.** Record both commits, tool versions, compiler flags, OS, chip, RAM, storage, power mode, memory budget, cache state and exact commands. Use the same machine and output volume. Alternate baseline and candidate order, include one untimed warm-up each, then at least five measured runs with fresh destinations. Report the median and range. Measure cold starts separately.
5. **Control acceleration.** Compare `shpack pack --cpu --jobs 1` and `--gpu --jobs 1` with other flags fixed, then vary job count. `--jobs` controls parallel image tasks. Each task can use additional threads. Log actual Metal training and delta counts where available. Measure optional `--gpu-zstd` separately on builds that support it. For Studio, `fusion` versus `metalfit` changes the codec too. Attribute that result to the whole mode.

### Measure and verify

- **Size** — Let `I` be the total included source file lengths and `O` the total output file lengths, in bytes. Report `I / O` and `100 × (1 − O / I)` for positive totals. For improvement over a baseline output `B` use `100 × (1 − O / B)`. Use sums before division. Label raw pixel bytes or disk allocation separately. For SHPACK count the complete file including the index and footer. Entry `stored` values explain payloads only.
- **Time and memory** — Time each CLI end to end, including startup, I/O, built-in verification and PNG export where applicable. Run independent checks outside those timers. Report wall time and peak resident set size (RSS) separately for packing and unpacking. macOS `/usr/bin/time -l` reports maximum RSS in bytes. Use a separate trace for GPU memory or kernel timing. Avoid adding overlapping unified-memory figures. `--max --budget 60` budgets additional trials only. A running trial may finish late.
- **Integrity** — Run `verify` and extract every result. Compare SHC dimensions and all straight RGBA bytes including hidden RGB against the shared input decoder, as in [test_parity.py](../src/archive/tests/test_parity.py). Check SHPACK for missing and extra paths, empty directories, permissions, lengths and SHA-256. Exclude Finder `.DS_Store` files only for new packs. For optimization, keep the old manifest intact and check that the new archive is no larger.
- **Decision** — List failures and ordinary-storage fallbacks. Exclude invalid round trips from rankings. On the same corpus and constraints, one result dominates another when it is no worse in size, encode time and decode time and improves at least one. Report the remaining trade-offs together. Repeat close results before claiming a win.

## 中文

以下是性能改动的手动复测建议。[测试脚本](../scripts/test.sh) 用生成的样本检查正确性。测试或 CI 通过不代表压缩率或速度达标。先执行 `make build` 和 `make test`，再运行下方[示例](#example)核对测量流程。示例使用简单的合成图，不适合作为编码器排名依据。

### 准备对照实验

1. **固定数据集** — 记录来源、授权、文件数、总字节数、尺寸，以及按路径排序的文件清单摘要。清单包含路径、长度和 SHA-256。分别报告彩色插画、照片、线稿、透明图、已压缩文件、混合目录和有意保留跨图复用关系的样本。公开报告仅附可再分发的样本。
2. **隔离测试数据** — 将原图与重复图、缩放版、裁剪版、分图、合成图分为同一组，再按组划分训练集、调参集和最终测试集。评分前固定参数。逐图训练与建字典时间计入编码，解码所需的附加数据计入产物大小，共用模型或解码器大小另列。
3. **统一还原目标** — SHC 与无损 PNG、WebP、JPEG XL 比较时从相同像素出发，统一透明度处理，检查全部通道。SHPACK 与 ZIP、7z 比较时使用完全相同的归档目录树，并注明元数据保留差异。单图与归档分表报告。
4. **固定环境** — 记录两个提交、工具版本、编译参数、系统、芯片、内存、存储、电源模式、内存预算、缓存状态和完整命令。在同一机器和输出卷交替运行基线与候选版本。各预热一次后，至少各测五次，每次使用全新输出路径。报告中位数与范围，冷启动单列。
5. **控制加速变量** — 固定其他参数，先比较 `shpack pack --cpu --jobs 1` 与 `--gpu --jobs 1`，再改变并行数。`--jobs` 控制图片任务数，内部线程另计。尽量记录实际发生的 Metal 训练与跨图差值计算次数。支持 `--gpu-zstd` 的构建另测该选项。Studio 的 `fusion` 与 `metalfit` 同时改变了编码算法，只能比较整个模式的效果。

### 测量与校验

- **体积** — 用 `I` 表示纳入统计的源文件总字节数，`O` 表示输出文件总字节数。两者均为正时，压缩倍率为 `I / O`，节省百分比为 `100 × (1 − O / I)`。若基线产物为 `B` 字节，相对基线缩小的百分比为 `100 × (1 − O / B)`。先求和再相除。裸像素字节数与磁盘分配量另列。SHPACK 按含索引和包尾的完整文件长度统计，条目 `stored` 只解释数据块大小。
- **时间与内存** — 分别测量 CLI 编码和解码的端到端耗时，包含启动、读写、内置校验和适用时的 PNG 导出。独立复核放在计时之外。分阶段报告实际耗时和常驻内存峰值（RSS）。macOS 的 `/usr/bin/time -l` 按字节报告最大 RSS。GPU 内存与内核时间另行采样，避免重复累加统一内存。`--max --budget 60` 只限制额外试压，已开始的单次试压可能超时完成。
- **完整性** — 每个产物都要执行 `verify` 并完整还原。参照 [test_parity.py](../src/archive/tests/test_parity.py)，以共用解码器输出为准，核对 SHC 尺寸及所有非预乘 RGBA 字节，包括全透明处的 RGB。SHPACK 核对路径增减、空目录、权限、长度及 SHA-256。仅新建归档时排除 Finder 的 `.DS_Store` 文件。优化旧包需保留完整清单，确认输出不大于输入。
- **判断结果** — 列明失败和回退到普通存储的数量。还原失败的结果不参与排名。在相同样本和约束下，如果一项方案的体积、编码时间和解码时间均不差于另一项，且至少一项更好，则前者占优。并列报告帕累托前沿上的方案。差距接近测量波动时追加复测。

## Example

Run from the repository root on macOS with Pillow and both CLI binaries built. The script uses a temporary directory, prints end-to-end seconds and peak RSS in bytes, and checks both outputs before cleanup.

在仓库根目录执行。需要 macOS、Pillow 和编译好的两个 CLI。脚本使用临时目录，输出端到端耗时（秒）与峰值 RSS（字节），校验两种产物后自动清理。

~~~sh
python3 -B - <<'PY'
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory
from time import perf_counter
from PIL import Image
import re

shc, pack = (Path("build/bin") / name for name in ("shc", "shpack"))

def timed(label, *args):
    start = perf_counter()
    result = run(["/usr/bin/time", "-l", *args], check=True, capture_output=True, text=True)
    elapsed = perf_counter() - start
    rss = re.search(r"(\d+)\s+maximum resident set size", result.stderr)
    print(label, f"{elapsed:.4f} s", rss[1] if rss else "unknown", "RSS bytes")
    print(result.stdout.strip())

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    src, image, preview = (root / p for p in ("test.png", "test.shc", "out.png"))
    bundle, restored = root / "test.shpack", root / "restored"
    pixels = Image.linear_gradient("L").resize((1024, 1024)).convert("RGBA")
    pixels.putpixel((0, 0), (23, 45, 67, 0))
    pixels.save(src)
    timed("SHC pack", shc, "pack", "fusion", src, image)
    timed("SHC unpack", shc, "unpack", "cpu", image, preview)
    run([shc, "verify", image], check=True)
    with Image.open(preview) as decoded:
        if decoded.size != pixels.size or decoded.convert("RGBA").tobytes() != pixels.tobytes():
            raise ValueError("SHC pixel mismatch")
    timed("SHPACK pack", pack, "pack", "--cpu", "--jobs", "1", bundle, src)
    timed("SHPACK unpack", pack, "unpack", "--jobs", "1", bundle, restored)
    run([pack, "verify", bundle], check=True)
    if list(restored.iterdir()) != [restored / src.name] or (restored / src.name).read_bytes() != src.read_bytes():
        raise ValueError("SHPACK file mismatch")
    for path in (src, image, bundle):
        print(path.name, path.stat().st_size, "bytes")
PY
~~~

## Report · 报告模板

Use one table per corpus and restoration target. Give the manifest hash, environment, commands, shared dependency sizes, actual CPU/GPU work, run count and ranges above it. Include fallback and failure counts even when zero.

每个数据集和还原目标单独制表。表前附清单摘要、环境、命令、共用依赖体积、实际 CPU/GPU 使用情况、轮数及波动范围。即使没有回退或失败，也要标明数量。

| Commit / mode 提交与模式 | Input B 输入 | Output B 输出 | Saved % 节省 | Pack s 编码中位数 | Unpack s 解码中位数 | Peak RSS MiB 编码 / 解码 | Verified / total 通过 / 总数 | Fallbacks 回退 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Baseline 基线 | — | — | — | — | — | — | — | — |
| Candidate 候选 | — | — | — | — | — | — | — | — |
