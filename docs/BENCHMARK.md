# Benchmarking Mica · Mica 基准测试

[Run index · 历次实测](../benchmark/) · [Build · 构建](BUILD.md) · [Architecture · 架构](ARCHITECTURE.md) · [中文](#中文)

[M4 and RTX 5060 · 双端实测](../benchmark/2026-12-31-macos-m4-metal/README.zh-CN.md) · [English](../benchmark/2026-12-31-macos-m4-metal/) · [Metal / CUDA CSV](../benchmark/2026-12-31-macos-m4-metal/comparison.csv)

Run the [Metal](METAL.md#复测) or [CUDA](CUDA.md#复测) preview on a local GPU. Single-image timings include host/device transfers and synchronization. Archive and per-process measurements include startup and file I/O. 两端使用同一套 QOI 筛选和校验，单图内存计时、完整归档和逐次冷启动分别报告。GitHub 托管构建的 CUDA 检查仅覆盖编译与解压后的程序包。

## Run on GitHub · 在 GitHub 上运行

Open [Actions → Build Mica](https://github.com/TianQijia/Mica/actions/workflows/build.yml). Choose **Run workflow** and select the ref, benchmark size and platform. See [GitHub's manual run instructions](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/manually-run-a-workflow) for account permissions. No local corpus or compilation is required.

打开 [Actions → Build Mica](https://github.com/TianQijia/Mica/actions/workflows/build.yml)，点击 **Run workflow**，选分支、测试规模和平台。GitHub 机器负责下载、校验输入、编译和计时，本机不需要准备数据。普通提交、PR 和发布标签不会启动这项测试。

| Input · 选项 | Effect · 作用 |
|---|---|
| `benchmark=off` | Normal build, tests and package checks · 默认执行常规构建、测试和打包检查 |
| `benchmark=sample` | First eligible PNG in each of 13 groups · 每组第一张合格图片，共 13 张 |
| `benchmark=full` | All 2,843 eligible PNGs, split by codec to fit [hosted job limits](https://docs.github.com/en/actions/reference/limits) · 全量 2,843 张，按编码器分组运行，可能耗时数小时 |
| `platform=windows`, `macos`, `both` | Windows x64, macOS arm64 or both · 选择一端或两端，仅影响基准测试 |

~~~sh
gh workflow run build.yml --ref main -f benchmark=sample -f platform=both
~~~

The **Summary** tab shows the CPU model, image metrics and archive totals. Under **Artifacts**, download the final `qoi-windows-…` or `qoi-macos-…` ZIP. Each contains `SUMMARY.md`, all three CSV tables, the raw `trials.csv`, both JSON reports and `jobs.json` with the source revision and executable hashes. Save wanted runs before the configured 30-day retention expires. The workflow never commits results or adds them to public releases.

在 **Summary** 查看处理器、单图和归档结果。在 **Artifacts** 下载 `qoi-windows-…` 或 `qoi-macos-…` 最终 ZIP。每份包含摘要、三张汇总表、逐图 CSV、两份 JSON 报告及记录提交和程序散列的 `jobs.json`。配置保留 30 天。要长期保存，可把结果整理到[历次实测](../benchmark/)，工作流不会自行提交或发布。

Hosted measurements use CPU codecs only, including SPD1 and FUS1. The full run separates standard formats and archives, Studio codecs, and CHR1 into three jobs per platform. Jobs share one build and checked input manifest, but their CPUs and background loads may differ. The collector recalculates the lossless frontier across the completed modes. Use the local protocol below to test GPU fitting and device-specific performance.

云端固定使用 CPU，包含 SPD1 和 FUS1。完整测试在每个平台分三组运行，分别负责标准格式与归档、Studio 其他 CPU 档位和 CHR1。各组使用同一份构建及输入清单，处理器和负载可能不同。汇总时重新计算无损档位的前沿。需要测 MGD1、VIV1、HUE1 训练或指定显卡时，请使用下方本机方案。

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

### macOS

After `make build`, compile the separate in-memory worker with `make benchmark-tools`. Start with the first eligible image by path in each group. For a complete pass, replace `--per-group 1` with `--all`. Use new output filenames for each run. Add `--warmup --runs 5` when comparing small differences.

执行 `make build` 后，用 `make benchmark-tools` 编译独立的内存测试程序。先测每组按路径排序的第一张合格图片。将 `--per-group 1` 换成 `--all` 可测全部合格图片。每次使用新的结果文件名。要比较细小差异，可追加 `--warmup --runs 5`。

~~~sh
make benchmark-tools
python3 -B scripts/benchmarks/check.py
python3 -B scripts/benchmark-images.py --per-group 1 --modes png jxl-e3 webp-z4 jpeg-q75 turbo metalfit --json build/benchmarks/images.json
python3 -B scripts/benchmark_qoi.py --per-group 1 --modes turbo quick light --csv build/benchmarks/cli.csv
python3 -B scripts/benchmark-archive.py --per-group 1 --modes fast balanced max --budget 60 --json build/benchmarks/archive.json
~~~

### Windows x64

Follow the [Windows build instructions](WINDOWS.md) first. The optional worker uses the same C++ measurement code. Set `MICA_GPU` to select one adapter for the whole pass. Five archive jobs are used here. Run the two programs sequentially on a quiet system. Windows reports the peak working set in bytes from the completed child process.

先按 [Windows 构建说明](WINDOWS.md)编译 x64。以下命令使用同一套 C++ 计时代码，单独编译测试程序并验证小样。正式测量时固定显卡、归档并发数和额外试压预算，串行执行两项测试。Windows 记录每个子进程的峰值工作集字节数。

~~~powershell
$env:Path = "$PWD\.venv\Scripts;$PWD\build\tools\llvm-mingw-20261215-ucrt-x86_64\bin;$env:Path"
$env:PYTHONUTF8 = "1"
$env:MICA_GPU = "nvidia"
cmake -S . -B build/windows-x64 -DMICA_BUILD_BENCHMARK=ON -DBUILD_TESTING=ON
cmake --build build/windows-x64 --target mica-bench shc shpack
ctest --test-dir build/windows-x64 -R benchmark_fixture --output-on-failure
.\build\windows-x64\bin\shpack.exe --devices
New-Item -ItemType Directory -Force build/benchmarks | Out-Null
$tar = "build/benchmarks/qoi_benchmark_suite.tar"
if (!(Test-Path $tar)) {
    curl.exe -fSL --retry 3 --continue-at - https://qoiformat.org/benchmark/qoi_benchmark_suite.tar -o "$tar.part"
    if ($LASTEXITCODE -ne 0) { throw "Download failed" }
    if ((Get-FileHash "$tar.part").Hash -ne "00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d") { throw "Wrong SHA-256" }
    Move-Item -LiteralPath "$tar.part" -Destination $tar
}
if ((Get-FileHash $tar).Hash -ne "00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d") { throw "Wrong SHA-256" }
$run = New-Item -ItemType Directory -Path ("build/benchmarks/run-" + (Get-Date -Format yyyyMMdd-HHmmss))
python -B -u scripts/benchmark-archive.py --all --jobs 5 --budget 60 --json "$run/archive.json"
python -B -u scripts/benchmark-images.py --all --csv "$run/trials.csv" --json "$run/images.json"
~~~

### SPD1 and FUS1 · 轻量拟合与动态字典

Use `--modes speed fusion` for an independent comparison of these two CPU encoders. Run from the repository root after building the worker and checking the input.

两端都可以用同一条命令单独测 SPD1 和 FUS1。先按上方步骤编译并核对输入。两档的前沿标记仅在这两种方案内计算。

~~~sh
python -B scripts/benchmark-images.py --all --modes speed fusion --csv build/benchmarks/speed-fusion.csv --json build/benchmarks/speed-fusion.json
~~~

### Menu scores

Studio and Archive use one formula and two independent references. [Windows](../benchmark/2026-12-30-windows-x64-rtx5060/menu.md) uses the same Windows x64 scores on both architectures and across GPU selections. [Mac](../benchmark/2026-12-30-macos-m4/menu.md) uses the M4 results. Scores include SHC headers, alpha and checksums. Both sample sizes have their own FUS1 baseline on each platform. Only complete 2,843-image measurements enter the platform's Pareto frontier. Neither the cloud runs nor the whole-file archive results feed the menu. [Compare the results](../benchmark/summary.md).

两端各自保留 9 档原始全量 SHC 实测。Windows 加入 SPD1、FUS1 和原 M4 前沿上的三种库封装档，合计 14 档。Mac 保留 19 档。两端分别对本机完整数据计算 ◆。每组首张合格图组成 13 张的抽样集。Windows 的四项抽样来自同机 GPU 对照，Mac 的六项抽样来自 M4 单轮测试，均以同组 FUS1 计分。缺少本平台完整记录时显示 —。智能均衡仍在用户的机器上抽样计时。原始数据包校验见上方，清单摘要见 [SETS](../scripts/benchmarks/hosted.py)。

Check the published tables offline without running the benchmarks. 在源码根目录运行以下命令即可核对两套分数和合表，无需重跑。

~~~sh
python -B scripts/benchmarks/menu_scores.py --check
python -B scripts/benchmarks/summary.py --check
~~~

To reproduce the supplemental M4 measurements, use the documented worker and input. 以下是 M4 补测批次的命令。

~~~sh
mkdir -p build/benchmarks/menu
run=build/benchmarks/menu
python3 -B scripts/benchmark-images.py --all --modes speed fusion --json "$run/pair.json"
python3 -B scripts/benchmark-images.py --all --modes fitted dict prism pro --json "$run/other.json"
python3 -B scripts/benchmark-images.py --all --modes jxl1 jxl jxl7 webp --json "$run/wrappers.json"
python3 -B scripts/benchmark-images.py --per-group 1 --menu --json "$run/sample.json"
python3 -B scripts/benchmarks/menu_scores.py --from-reports "$run/pair.json" "$run/other.json" "$run/wrappers.json" "$run/sample.json"
python3 -B scripts/benchmarks/menu_scores.py --check
~~~

The Windows supplemental measurements use two CPU batches. The importer reuses the saved paired trials and matching FUS1 sample. See the [Windows run](../benchmark/2026-12-30-windows-x64-menu/) for exact revisions. Only import when updating the published reference.

以下两批是 Windows 全量补测。导入时还会核对仓库内已保存的配对测试和对应的 FUS1 样本。只有更新参考分时才需要运行导入，之后用 `python -B scripts/benchmarks/summary.py` 刷新合表。

~~~powershell
$env:MICA_GPU = "cpu"
$run = New-Item -ItemType Directory -Path ("build/benchmarks/score-" + (Get-Date -Format yyyyMMdd-HHmmss))
python -B scripts/benchmark-images.py --all --modes speed fusion --json "$run/pair.json"
python -B scripts/benchmark-images.py --all --modes jxl1 jxl webp --json "$run/wrappers.json"
python -B scripts/benchmarks/menu_scores.py --platform windows --from-reports "$run/pair.json" "$run/wrappers.json"
~~~

### CPU and GPU · 同机对照

Use the same model, input and number of lanes for each pair. Compare `cpu` with `gpu` (PYM1) and `fastcpu` with `fastgpu` (PYF1). Device setup and model upload occur before the encoder timer. Both timed paths include the full stream and checksums. The GPU modes also time the dispatch and transfer of per-image predictions. `gpufit`, `vivid` and `hue` use GPU training with CPU decoding and have no equivalent CPU training switch.

PYM1 和 PYF1 各有对应的 CPU 和 GPU 实现，可在同一台机器上逐对比较。以下命令每组取一张，先预热一次，再测三轮。保留了历史模式名 `metal`、`fastmetal`、`metalfit`，它们在 Windows 的 CSV 中对应 Direct3D 11。计时排除设备初始化和模型载入，计入预测数据传输、计算、码流和校验。GPU 训练档不能用另一种 CPU 编码器的耗时计算硬件加速比。

~~~powershell
foreach ($card in 'nvidia', 'intel') {
    $env:MICA_GPU = $card
    .\build\windows-x64\bin\shc.exe --devices
    python -B scripts/benchmark-images.py --per-group 1 --warmup --runs 3 --modes cpu gpu fastcpu fastgpu gpufit vivid hue --json "$run/$card.json" --csv "$run/$card.csv"
    if ($LASTEXITCODE -ne 0) { throw "Benchmark failed on $card" }
}
~~~

### Save a run · 整理记录

Save `images.json` and `archive.json` from the same input set in a local directory. The [exporter](../scripts/benchmarks/record.py) checks their manifest, totals, group breakdown and verified archive counts. It writes `images.csv`, `groups.csv` and `archive.csv` into a new directory. Archive repetitions get a row per round. The image reports keep the benchmark worker's aggregate statistics, including the pooled byte histogram for H₀.

把同批输入生成的两个 JSON 放入同一本地目录。运行下方命令时将示例路径换成实际目录。脚本检查输入清单、分组汇总和归档校验数量，只会新建结果目录。再按[历次实测](../benchmark/)补充双语报告、环境、命令和索引。原始逐图日志无需提交。

~~~sh
python -B scripts/benchmarks/record.py build/benchmarks/run-name benchmark/YYYY-MM-DD-platform-hardware
~~~

### Shared protocol · 共同规则

- **Selection** · One 16-bit file and three files with an invalid ending or checksum are ineligible. One further image exceeds WebP’s 16,383-pixel side limit. All three scripts use this common set of 2,843 images, even when testing a single mode. A manifest hashes one UTF-8 line per image, `path<TAB>byte_count<TAB>sha256<LF>`, sorted by path.
- **Timing** · CLI times include process startup, I/O and PNG output. The separate archive script times one complete SHPACK per mode and checks each restored path and SHA-256 outside the timers. Size includes the index and footer. Bits per pixel (bpp) are eight times total output bytes divided by total source pixels. Zero-order byte entropy H₀ is `−Σ pᵢ log₂ pᵢ` in bits per byte and describes the output byte distribution.
- **样本** · 排除 1 张 16 位 PNG、3 张结尾或校验异常的 PNG 和 1 张单边超过 WebP 上限 16,383 像素的图。三个脚本都固定使用这 2,843 张的交集。清单按路径排序，每行含路径、长度和 SHA-256，以制表符分隔，UTF-8 编码、LF 换行。
- **计量** · 单图命令行计时包含进程启动、读写和 PNG 输出。归档按模式分别生成一个完整 SHPACK，包体计入索引和包尾。在计时外逐文件复核还原路径与 SHA-256。每像素位数 bpp 等于总输出字节数乘 8 再除以总像素数。零阶字节熵 H₀ 的单位是比特/字节，描述成品中字节的分布。

### In-memory images · 单图内存测试

[The image driver](../scripts/benchmark-images.py) decodes each input PNG once to straight RGB8 or RGBA8. It supplies identical pixels to all candidates, with no source file bytes, profiles or paths. [The worker](../scripts/benchmarks/image.mm) rotates the order across images. The encoder timer includes all work inside the mode, per-image fitting, alpha and the complete output stream. The decoder timer includes reconstruction and built-in stream checks. Input conversion, program startup, independent comparisons and histograms are outside both timers.

- `png`, `jxl-e1`, `jxl-e3`, `jxl-e7` and `webp-z4` write self-contained standard images with [the linked libraries](../scripts/benchmarks/standards.hpp). PNG uses libpng's default writer. JPEG XL and WebP preserve colors beneath zero alpha. Studio entries include the complete SHC stream, its checksums and any separate alpha plane.
- Timings start and end with each implementation's native pixel layout. SHC uses RGB and an optional separate alpha plane. Standard formats use interleaved RGB or RGBA. Layout conversion and model initialization precede the timer.
- Ordinary `jpeg-q75` uses baseline lossy JPEG, quality 75 and 4:2:0 chroma subsampling on opaque images only. Compare it only to the matching `opaque` or `opaque_groups` rows in the JSON file. RGB PSNR uses the sum of squared errors across all RGB samples in this subset. It never participates in the lossless frontier.
- The default comparison includes 19 SHC presets and the standard formats. Use `--menu` for all 25 fixed SHC options or `--modes` to run a subset. The SHC mode `archive` compares two pixel streams for one image. The separate Archive benchmark packs the original files as one `.shpack`.
- Tables use the arithmetic mean of per-image encode and decode times. With repeated runs, take each image’s median time before averaging. Count the mean output bytes over runs, then sum across images before computing bpp. H₀ uses pooled output byte counts for each codec.

[单图脚本](../scripts/benchmark-images.py)将 PNG 解码为非预乘 RGB8 或 RGBA8，让各方案读取同一份像素。编码器拿不到原始文件字节、色彩配置和路径。[计时程序](../scripts/benchmarks/image.mm)逐图轮换顺序。编码包含档位内部选优、逐图拟合、透明度与完整封装，解码包含像素还原及格式内部校验。输入转换、进程启动、逐像素比对和直方图统计均在计时外完成。

- `png`、`jxl-e1`、`jxl-e3`、`jxl-e7` 和 `webp-z4` 输出标准格式。PNG 采用 libpng 默认参数。JPEG XL 和 WebP 保留全透明处的 RGB。Studio 的档位按完整 SHC 计量，包含校验和独立透明度数据。
- 计时按各实现的原生内存布局进行。SHC 将 RGB 与可选的透明通道分开，标准格式采用交错 RGB 或 RGBA。布局转换和模型初始化在计时前完成。
- 普通 JPEG 采用有损的基线 JPEG、质量 75、4:2:0 色度抽样，仅测不透明图片。JSON 中 `opaque` 和 `opaque_groups` 同时列出相同子集上的其他方案，方便同图比较。RGB PSNR 用全部 RGB 样本的总平方误差计算。有损 JPEG 不参与无损帕累托前沿。
- 除了标准格式，默认测试 19 个 SHC 档位。使用 `--menu` 测全部 25 个固定档位，或用 `--modes` 指定其中几项。Studio 的 `archive` 是一张图的双路选优。Archive 测试则将全部原始文件打成一个 `.shpack`。
- 单图耗时取逐图算术平均。多轮时先对每张图取中位时间再平均，体积按多轮平均字节求和后计算 bpp。H₀ 基于该方案全部成品汇总的字节直方图。

## English

This is a suggested manual protocol for performance claims. [The test suite](../scripts/test.sh) checks correctness on generated files. A passing test or CI run gives no speed or size guarantee. Run `make build` and `make test` first. The shared [example](#example) checks the measurement setup. Its synthetic pattern is too simple to rank codecs.

### Prepare a fair comparison

1. **Freeze the corpus.** Record the source, license, file count, byte count, dimensions and a hash of a sorted path, length and SHA-256 manifest. Separate color illustrations, photos, line art, alpha images, already-compressed files, mixed trees and deliberate cross-image reuse. Use only redistributable samples in public reports.
2. **Hold out test data.** Group duplicates, resizes, crops, panels and composites with their source before splitting training, tuning and final test data. Freeze settings before scoring. Include per-image fitting and dictionary building in encode time, all required side data in output size and any shared model or decoder size in a separate column.
3. **Compare equivalent outputs.** For SHC and lossless PNG, WebP or JPEG XL, start from the same decoded pixels, use matching alpha handling and verify every channel. For SHPACK, ZIP or 7z use the same included file tree and report any differences in metadata preservation. Keep image and archive results separate.
4. **Fix conditions.** Record both commits, tool versions, compiler flags, OS, chip, RAM, storage, power mode, memory budget, cache state and exact commands. Use the same machine and output volume. Alternate baseline and candidate order, include one untimed warm-up each, then at least five measured runs with fresh destinations. Report the median and range. Measure cold starts separately.
5. **Control acceleration.** Compare `shpack pack --cpu --jobs 1` and `--gpu --jobs 1` with other flags fixed, then vary job count. `--jobs` controls concurrent archive tasks. Independent file workers cap adjustable internal codec threads; fixed-lane neural streams and ordered dependency work retain their original worker counts. Log actual GPU training and delta counts where available. Measure optional `--gpu-zstd` separately on builds that support it. For Studio, `turbo` versus `metalfit` changes the codec too. Attribute that result to the whole mode.

### Measure and verify

- **Size** — Let `I` be the total included source file lengths and `O` the total output file lengths, in bytes. Report `I / O` and `100 × (1 − O / I)` for positive totals. For improvement over a baseline output `B` use `100 × (1 − O / B)`. Use sums before division. Label raw pixel bytes or disk allocation separately. For SHPACK count the complete file including the index and footer. Entry `stored` values explain payloads only.
- **Time and memory** — Time each CLI end to end, including startup, I/O, built-in verification and PNG export where applicable. Run independent checks outside those timers. Report wall time and peak resident set size (RSS) separately for packing and unpacking. macOS `/usr/bin/time -l` reports maximum RSS in bytes. Use a separate trace for GPU memory or kernel timing. Avoid adding overlapping unified-memory figures. `--max --budget 60` budgets additional trials only. A running trial may finish late.
- **Integrity** — Run `verify` and extract every result. Compare SHC dimensions and all straight RGBA bytes including hidden RGB against the shared input decoder, as in [test_parity.py](../tests/integration/test_parity.py). Check SHPACK for missing and extra paths, empty directories, permissions, lengths and SHA-256. Exclude Finder `.DS_Store` files only for new packs. For optimization, keep the old manifest intact and check that the new archive is no larger.
- **Decision** — List failures and ordinary-storage fallbacks. Exclude invalid round trips from rankings. On the same corpus and constraints, one result dominates another when it is no worse in size, encode time and decode time and improves at least one. Report the remaining trade-offs together. Repeat close results before claiming a win.

## 中文

以下是性能改动的手动复测建议。[测试脚本](../scripts/test.sh) 用生成的样本检查正确性。测试或 CI 通过不代表压缩率或速度达标。先执行 `make build` 和 `make test`，再运行下方[示例](#example)核对测量流程。示例使用简单的合成图，不适合作为编码器排名依据。

### 准备对照实验

1. **固定数据集** — 记录来源、授权、文件数、总字节数、尺寸，以及按路径排序的文件清单摘要。清单包含路径、长度和 SHA-256。分别报告彩色插画、照片、线稿、透明图、已压缩文件、混合目录和有意保留跨图复用关系的样本。公开报告仅附可再分发的样本。
2. **隔离测试数据** — 将原图与重复图、缩放版、裁剪版、分图、合成图分为同一组，再按组划分训练集、调参集和最终测试集。评分前固定参数。逐图训练与建字典时间计入编码，解码所需的附加数据计入产物大小，共用模型或解码器大小另列。
3. **统一还原目标** — SHC 与无损 PNG、WebP、JPEG XL 比较时从相同像素出发，统一透明度处理，检查全部通道。SHPACK 与 ZIP、7z 比较时使用完全相同的归档目录树，并注明元数据保留差异。单图与归档分表报告。
4. **固定环境** — 记录两个提交、工具版本、编译参数、系统、芯片、内存、存储、电源模式、内存预算、缓存状态和完整命令。在同一机器和输出卷交替运行基线与候选版本。各预热一次后，至少各测五次，每次使用全新输出路径。报告中位数与范围，冷启动单列。
5. **控制加速变量** — 固定其他参数，先比较 `shpack pack --cpu --jobs 1` 与 `--gpu --jobs 1`，再改变并行数。`--jobs` 控制并发归档任务数。独立文件任务限制可调内部编解码线程数，固定路数的神经网络码流和有序依赖任务仍采用原线程数。尽量记录实际发生的 GPU 训练与跨图差值计算次数。支持 `--gpu-zstd` 的构建另测该选项。Studio 的 `turbo` 与 `metalfit` 同时改变了编码算法，只能比较整个模式的效果。

### 测量与校验

- **体积** — 用 `I` 表示纳入统计的源文件总字节数，`O` 表示输出文件总字节数。两者均为正时，压缩倍率为 `I / O`，节省百分比为 `100 × (1 − O / I)`。若基线产物为 `B` 字节，相对基线缩小的百分比为 `100 × (1 − O / B)`。先求和再相除。裸像素字节数与磁盘分配量另列。SHPACK 按含索引和包尾的完整文件长度统计，条目 `stored` 只解释数据块大小。
- **时间与内存** — 分别测量 CLI 编码和解码的端到端耗时，包含启动、读写、内置校验和适用时的 PNG 导出。独立复核放在计时之外。分阶段报告实际耗时和常驻内存峰值（RSS）。macOS 的 `/usr/bin/time -l` 按字节报告最大 RSS。记录进程及线程累计用户态、内核态 CPU 时间，以 (user + sys) / wall 估算实际平均使用的逻辑 CPU 核数，同时报告 `--jobs 1/2/4/8` 扩展曲线；线程数量本身不能证明多核并行。GPU 内存与内核时间另行采样，避免重复累加统一内存。`--max --budget 60` 只限制额外试压，已开始的单次试压可能超时完成。
- **完整性** — 每个产物都要执行 `verify` 并完整还原。参照 [test_parity.py](../tests/integration/test_parity.py)，以共用解码器输出为准，核对 SHC 尺寸及所有非预乘 RGBA 字节，包括全透明处的 RGB。SHPACK 核对路径增减、空目录、权限、长度及 SHA-256。仅新建归档时排除 Finder 的 `.DS_Store` 文件。优化旧包需保留完整清单，确认输出不大于输入。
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
