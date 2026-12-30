# Benchmarking Mica · Mica 基准测试

[Build · 构建](BUILD.md) · [Architecture · 架构](ARCHITECTURE.md) · [中文](#中文)

## QOI Benchmark Suite

The default image corpus is the [QOI Benchmark Suite](https://qoiformat.org/benchmark/). The [public tar](https://qoiformat.org/benchmark/qoi_benchmark_suite.tar) is 1,147,070,464 bytes. It contains 2,848 PNGs in 13 groups, plus directories and other files. Keep one local copy for repeat runs. The scripts read regular PNG members directly and never execute files from the suite.

默认使用 [QOI 官方基准集](https://qoiformat.org/benchmark/)，原始包 1,147,070,464 字节。包内 13 组共有 2,848 张 PNG，另有目录和说明等条目。第一次下载后可以保留一份原始包，换机时先核对 SHA-256。脚本只读取常规 PNG 文件，无需手动解压。

~~~sh
mkdir -p build/benchmarks
tarball=build/benchmarks/qoi_benchmark_suite.tar
sha=00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d
if [ ! -f "$tarball" ]; then
  curl --fail --location --retry 3 --continue-at - https://qoiformat.org/benchmark/qoi_benchmark_suite.tar -o "$tarball.part" &&
    echo "$sha  $tarball.part" | shasum -a 256 -c - && mv -n "$tarball.part" "$tarball"
fi
echo "$sha  $tarball" | shasum -a 256 -c -
~~~

After `make build`, compile the separate in-memory worker with `make benchmark-tools`. Start with the first eligible image by path in each group. For a complete pass, replace `--per-group 1` with `--all`. Use new output filenames for each run. Add `--warmup --runs 5` when comparing small differences.

执行 `make build` 后，用 `make benchmark-tools` 编译独立的内存测试程序。先测每组按路径排序的第一张合格图片。将 `--per-group 1` 换成 `--all` 可测全部合格图片。每次使用新的结果文件名。要比较细小差异，可追加 `--warmup --runs 5`。

~~~sh
make benchmark-tools
python3 -B scripts/benchmarks/check.py
python3 -B scripts/benchmark-images.py --per-group 1 --modes png jxl-e3 webp-z4 jpeg-q75 turbo metalfit --json build/benchmarks/images.json
python3 -B scripts/benchmark_qoi.py --per-group 1 --modes turbo quick light --csv build/benchmarks/cli.csv
python3 -B scripts/benchmark-archive.py --per-group 1 --modes fast balanced max --budget 60 --json build/benchmarks/archive.json
~~~

- **Selection** · One 16-bit file and three files with an invalid ending or checksum are ineligible. One further image exceeds WebP’s 16,383-pixel side limit. All three scripts use this common set of 2,843 images, even when testing a single mode. A manifest hashes one UTF-8 line per image, `path<TAB>byte_count<TAB>sha256<LF>`, sorted by path.
- **Timing** · CLI times include process startup, I/O and PNG output. The separate archive script times one complete SHPACK per mode and checks each restored path and SHA-256 outside the timers. Size includes the index and footer. Bits per pixel (bpp) are eight times total output bytes divided by total source pixels. Zero-order byte entropy H₀ is `−Σ pᵢ log₂ pᵢ` in bits per byte and describes the output byte distribution.
- **样本** · 排除 1 张 16 位 PNG、3 张结尾或校验异常的 PNG 和 1 张单边超过 WebP 上限 16,383 像素的图。三个脚本都固定使用这 2,843 张的交集。清单按路径排序，每行含路径、长度和 SHA-256，以制表符分隔，UTF-8 编码、LF 换行。
- **计量** · 单图命令行计时包含进程启动、读写和 PNG 输出。归档按模式分别生成一个完整 SHPACK，包体计入索引和包尾。在计时外逐文件复核还原路径与 SHA-256。每像素位数 bpp 等于总输出字节数乘 8 再除以总像素数。零阶字节熵 H₀ 的单位是比特/字节，描述成品中字节的分布。

### In-memory images · 单图内存测试

[The image driver](../scripts/benchmark-images.py) decodes each input PNG once to straight RGB8 or RGBA8. It supplies identical pixels to all candidates, with no source file bytes, profiles or paths. [The worker](../scripts/benchmarks/image.mm) rotates the order across images. The encoder timer includes all work inside the mode, per-image fitting, alpha and the complete output stream. The decoder timer includes reconstruction and built-in stream checks. Input conversion, program startup, independent comparisons and histograms are outside both timers.

- `png`, `jxl-e1`, `jxl-e3`, `jxl-e7` and `webp-z4` write self-contained standard images with [the linked libraries](../scripts/benchmarks/standards.hpp). PNG uses libpng's default writer. JPEG XL and WebP preserve colors beneath zero alpha. Studio entries include the complete SHC stream, its checksums and any separate alpha plane.
- Timings start and end with each implementation's native pixel layout. SHC uses RGB and an optional separate alpha plane. Standard formats use interleaved RGB or RGBA. Layout conversion and model initialization precede the timer.
- Ordinary `jpeg-q75` uses baseline lossy JPEG, quality 75 and 4:2:0 chroma subsampling on opaque images only. Compare it only to the matching `opaque` or `opaque_groups` rows in the JSON file. RGB PSNR uses the sum of squared errors across all RGB samples in this subset. It never participates in the lossless frontier.
- The Studio shortlist consists of the nine modes previously marked ◆ on the illustration set, alongside the standard formats. Use `--modes` to run a subset. The SHC mode `archive` compares two pixel streams for one image. The separate Archive benchmark packs the original files as one `.shpack`.
- Tables use the arithmetic mean of per-image encode and decode times. With repeated runs, take each image’s median time before averaging. Count the mean output bytes over runs, then sum across images before computing bpp. H₀ uses pooled output byte counts for each codec.

[单图脚本](../scripts/benchmark-images.py)将 PNG 解码为非预乘 RGB8 或 RGBA8，让各方案读取同一份像素。编码器拿不到原始文件字节、色彩配置和路径。[计时程序](../scripts/benchmarks/image.mm)逐图轮换顺序。编码包含档位内部选优、逐图拟合、透明度与完整封装，解码包含像素还原及格式内部校验。输入转换、进程启动、逐像素比对和直方图统计均在计时外完成。

- `png`、`jxl-e1`、`jxl-e3`、`jxl-e7` 和 `webp-z4` 输出标准格式。PNG 采用 libpng 默认参数。JPEG XL 和 WebP 保留全透明处的 RGB。Studio 的档位按完整 SHC 计量，包含校验和独立透明度数据。
- 计时按各实现的原生内存布局进行。SHC 将 RGB 与可选的透明通道分开，标准格式采用交错 RGB 或 RGBA。布局转换和模型初始化在计时前完成。
- 普通 JPEG 采用有损的基线 JPEG、质量 75、4:2:0 色度抽样，仅测不透明图片。JSON 中 `opaque` 和 `opaque_groups` 同时列出相同子集上的其他方案，方便同图比较。RGB PSNR 用全部 RGB 样本的总平方误差计算。有损 JPEG 不参与无损帕累托前沿。
- 除标准格式外，Studio 仅测此前插画数据上标有 ◆ 的九档。可用 `--modes` 指定其中几项。Studio 的 `archive` 是一张图的双路选优。Archive 测试则将全部原始文件打成一个 `.shpack`。
- 单图耗时取逐图算术平均。多轮时先对每张图取中位时间再平均，体积按多轮平均字节求和后计算 bpp。H₀ 基于该方案全部成品汇总的字节直方图。

### Apple M4 · Mica 1.1.0

[Images and P95](benchmarks/qoi-m4-images.csv) · [13 groups](benchmarks/qoi-m4-groups.csv) · [Archive](benchmarks/qoi-m4-archive.csv) · [Release source](https://github.com/TianQijia/Mica/tree/v1.1.0)

| Condition · 条件 | Value · 实测记录 |
|---|---|
| Hardware · 硬件 | Apple M4 (Mac16,10), 4 performance + 6 efficiency cores, 32 GiB |
| Build · 构建 | macOS 26.5.2 (25F84), macOS 26.2 SDK, Apple Clang 17.0.0, arm64, Python 3.13.3, Pillow 11.3.0 |
| Libraries · 依赖 | libjxl 0.13.0, WebP 1.6.0, libpng 1.6.53, libjpeg-turbo 3.1.4.1, Zstandard 1.5.7_1, zlib-ng 2.2.4, system zlib |
| Input · 输入 | 2,843 PNGs, 1,128,850,607 bytes, 1,278,278,638 pixels, 16 × 32 to 4,278 × 4,222 by area |
| Manifest · 清单 SHA-256 | `019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b` |
| Archive · 归档 | Five jobs, default Metal eligibility, 60 seconds of optional trials in Maximum, temporary files on the internal volume |
| Measurement · 测量 | One measured pass, no per-image warm-up. Archive and image timings ran sequentially. |

Run these commands from this checkout after the build and checksum steps above. The benchmark worker uses the Studio 1.5 backend and its normal compiler flags. The archive command uses a local build of the tagged `shpack`. The test scripts and raw corpus are separate from the downloads.

在本仓库中完成上述构建和校验步骤后，运行以下命令。单图用 Studio 1.5 编解码实现和相同的编译参数，归档用正式版源码本地编译的 `shpack`。单轮计时，每张图不单独预热。两项测试串行执行。测试程序和数据集均未装进发行包。

~~~sh
run="$(mktemp -d "$PWD/build/benchmarks/run.XXXXXXXX")"
python3 -B scripts/benchmark-archive.py --all --jobs 5 --budget 60 --json "$run/archive.json"
python3 -B scripts/benchmark-images.py --all --csv "$run/images.csv" --json "$run/images.json"
echo "$run"
~~~

The historical Studio candidates are `vivid`, `hue`, `metalfit`, `turbo`, `archive`, `quick`, `quality`, `light` and `chroma`. The original experiment included additional candidates on the first 1,200 images. We retained just the requested rows, then measured the remaining 1,643 images with the shortlist. No time spent on the discarded modes or between batches is attributed to these rows. This changes the rotation of the modes, so treat small timing differences as provisional.

Studio 的九个候选档位为 `vivid`、`hue`、`metalfit`、`turbo`、`archive`、`quick`、`quality`、`light` 和 `chroma`。前 1,200 张也测了其他档位，汇总时仅保留指定方案的记录。后 1,643 张沿用这份精简名单。已剔除方案的耗时与两批之间的等待时间均未计入表格。两批测试的轮换顺序有变化，耗时接近时不宜推断稳定排名。

The `full` rows compare lossless outputs on the common set. The `opaque` rows restrict every mode to images with no transparency. P95 is the observation at rank `ceil(0.95 × N)` in ascending time order. A lossless row is on the frontier when no other tested lossless row in that subset matches or improves all three unrounded metrics and improves at least one. Studio 1.5’s menu retains the separate historical 34-illustration reference.

Archive's `kind_*` counts partition the files. The `codec_*` columns describe the inner pixels of those same entries when present. A plain or Zstandard entry can be the most efficient exact representation. In this run Maximum took 58.07 s more than Balanced to save another 17.43 MiB. The 60 s cap covers optional trials only. The modes also differ in their baseline choices, so their size ordering can change on other corpora.

`full` 表示全部共同合格的无损样本，`opaque` 表示各方案都仅取不透明图片。P95 取耗时从小到大第 `ceil(0.95 × N)` 项。若本组其他无损方案均无法在三项未取整的指标上同时不差于该方案且至少一项更好，则该方案位于前沿。Studio 1.5 菜单另标明采用历史 34 幅插画参考分。

归档明细中的 `kind_*` 按最终存储类型统计文件，`codec_*` 解释其中使用了哪种像素编码，不能与前者相加。原样存储或 Zstandard 也可能是保留原件最省空间的选择。本轮「极致优化」比「智能均衡」多用 58.07 秒，额外节省 17.43 MiB。60 秒预算仅限制额外试压。两档的基础选项也有差异，换一批图片后体积排序可能改变。

### What stayed as ordinary data · 哪些文件沿用普通存储

For diagnosis, we replayed Balanced on the same manifest and recorded the decisions in [PNG recognition](../src/archive/formats.cpp) and [payload selection](../src/archive/shpack.cpp). The replay matched the timed run’s size of 917,059,183 bytes and all entry-kind and codec counts. Its diagnostic time is excluded. The 1,334 image and cross-image records and two duplicate references are outside the table.

为查明原因，另用相同清单复跑「智能均衡」，记录 [PNG 还原参数匹配](../src/archive/formats.cpp)和[存储方式选择](../src/archive/shpack.cpp)的结果。复跑包为 917,059,183 字节，各存储类型和内部编码数量均与计时轮一致。诊断耗时未计入成绩。下表不含 1,334 条图像及跨图记录和 2 条重复引用。

| Reason · 原因 | Original PNG bytes · 输入字节 | Store · 原样 | Zstandard | Files · 张 |
|---|---:|---:|---:|---:|
| Indexed color · 调色板 | 38,617,279 | 986 | 64 | 1,050 |
| Grayscale · 灰度 | 378,422 | 6 | 6 | 12 |
| Interlaced RGB(A) · 交错图 | 3,018,225 | 7 | 1 | 8 |
| No exact DEFLATE match · 未能复现原压缩数据 | 499,972,523 | 240 | 148 | 388 |
| Larger image stream · 图像码流更大 | 6,122,839 | 17 | 14 | 31 |
| Recipe and index costs · 计入还原参数及索引后无收益 | 1,324,910 | 2 | 13 | 15 |
| Ordinary plan already competitive · 普通存储已不大于候选 | 1,614,644 | 0 | 3 | 3 |
| **Total · 合计** | **551,048,842** | **1,258** | **249** | **1,507** |

One additional indexed PNG was an exact duplicate. The 388 files without a DEFLATE match accounted for 44.29% of input bytes. Even retaining the original scanline filters, chunk sizes and metadata, Archive needs the same compressed stream to reproduce a PNG byte for byte. The ordinary storage path provides that guarantee.

还有一张调色板图与已有文件重复，已单独去重。388 张未能复现原压缩数据的图片占输入总字节数的 44.29%。即使已记录 PNG 每行的滤波方式、分块长度和元数据，仍需复现原来的压缩码流才能逐字节还原。无法匹配时，Archive 通过普通存储保留原件。

**Example · `photo_kodak/kodim03.png`**
The original 502,888-byte PNG uses the Sub filter on all 512 rows and a single IDAT chunk. Re-encoding the same 768 × 512 RGB samples with the default libpng writer used a different filter on 507 rows and produced 67 IDAT chunks, totaling 549,670 bytes for the entire file. Both decoded RGB buffers matched byte for byte. MGD1 stored the pixels in a 313,952-byte SHC. Balanced retained all 502,888 source bytes.

这张帽子照片的原 PNG 共 502,888 字节，512 行全部采用 Sub 滤波，图像数据集中在一个 IDAT 块里。把相同的 768 × 512 个 RGB 像素交给 libpng 默认编码器重写，507 行换了滤波方式，图像数据分成 67 个 IDAT 块，整份文件变为 549,670 字节。两份 PNG 解出的 RGB 逐字节相同。MGD1 用 313,952 字节的 SHC 保留画面，Archive 的智能均衡模式保留原来的 502,888 字节。

## English

This is a suggested manual protocol for performance claims. [The test suite](../scripts/test.sh) checks correctness on generated files. A passing test or CI run gives no speed or size guarantee. Run `make build` and `make test` first. The shared [example](#example) checks the measurement setup. Its synthetic pattern is too simple to rank codecs.

### Prepare a fair comparison

1. **Freeze the corpus.** Record the source, license, file count, byte count, dimensions and a hash of a sorted path, length and SHA-256 manifest. Separate color illustrations, photos, line art, alpha images, already-compressed files, mixed trees and deliberate cross-image reuse. Use only redistributable samples in public reports.
2. **Hold out test data.** Group duplicates, resizes, crops, panels and composites with their source before splitting training, tuning and final test data. Freeze settings before scoring. Include per-image fitting and dictionary building in encode time, all required side data in output size and any shared model or decoder size in a separate column.
3. **Compare equivalent outputs.** For SHC and lossless PNG, WebP or JPEG XL, start from the same decoded pixels, use matching alpha handling and verify every channel. For SHPACK, ZIP or 7z use the same included file tree and report any differences in metadata preservation. Keep image and archive results separate.
4. **Fix conditions.** Record both commits, tool versions, compiler flags, OS, chip, RAM, storage, power mode, memory budget, cache state and exact commands. Use the same machine and output volume. Alternate baseline and candidate order, include one untimed warm-up each, then at least five measured runs with fresh destinations. Report the median and range. Measure cold starts separately.
5. **Control acceleration.** Compare `shpack pack --cpu --jobs 1` and `--gpu --jobs 1` with other flags fixed, then vary job count. `--jobs` controls parallel image tasks. Each task can use additional threads. Log actual Metal training and delta counts where available. Measure optional `--gpu-zstd` separately on builds that support it. For Studio, `turbo` versus `metalfit` changes the codec too. Attribute that result to the whole mode.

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
5. **控制加速变量** — 固定其他参数，先比较 `shpack pack --cpu --jobs 1` 与 `--gpu --jobs 1`，再改变并行数。`--jobs` 控制图片任务数，内部线程另计。尽量记录实际发生的 Metal 训练与跨图差值计算次数。支持 `--gpu-zstd` 的构建另测该选项。Studio 的 `turbo` 与 `metalfit` 同时改变了编码算法，只能比较整个模式的效果。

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
    timed("SHC pack", shc, "pack", "turbo", src, image)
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
