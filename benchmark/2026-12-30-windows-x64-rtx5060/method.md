# Windows x64 · QOI · 2026-12-30

[中文结果](README.zh-CN.md) · [English results](README.md) · [Protocol · 复测步骤](../../docs/BENCHMARK.md) · [Apple M4](../2026-12-30-macos-m4/)

## Setup · 环境

| Condition · 条件 | Value · 记录 |
|---|---|
| Source · 代码 | [5d306a2](https://github.com/TianQijia/Mica/tree/5d306a27957516c3b4452a88cac2456510b3cd62) · Windows port before the 1.2.0 version bump · Studio 1.5, Archive 1.4 |
| System · 系统 | Windows 11 Pro x64, build 26200 · Intel Core Ultra 7 265, 20 cores · 32 GiB · internal NVMe · Balanced power plan |
| GPU | NVIDIA GeForce RTX 5060 · driver 32.0.15.9595 · Direct3D 11 · `MICA_GPU=nvidia` |
| Compiler · 编译 | LLVM-MinGW 20261215 UCRT x86_64, Clang 23.1.8 · CMake Release, `-O3 -ffp-contract=off` |
| Test tools · 测试脚本 | CPython 3.12.14 · Pillow 13.0.0 |
| Libraries · 依赖 | libjxl 0.13.0, libwebp 1.6.0, libpng 1.6.53, libjpeg-turbo 3.1.4.1, Zstandard 1.5.7, zlib-ng 2.2.4, zlib 1.3.2 |
| Input · 输入 | [QOI Benchmark Suite](https://qoiformat.org/benchmark/) · 1,147,070,464 B · 13 groups, 2,848 PNGs |
| Tar SHA-256 | `00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d` |
| Selected · 纳入 | 2,843 images · 1,128,850,607 B · 1,278,278,638 pixels · 2,127 opaque images |
| Manifest SHA-256 | `019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b` |
| Worker SHA-256 | `d3e1f08bad6656a9bfdfffa5bb1b205a3022974dcf9d20239453640dc010f55d` |
| shpack SHA-256 | `f4aed6eb81e11540b82ef9052fb558c55e78f4c20b55b6b0ea39cc2ff622101a` |

The benchmark used a fixed copy of the executables and scripts from the revision above. The archive and image passes ran sequentially on December 30, starting at 15:10 and 15:26 UTC+8. Each measured one round with no per-image warm-up. Development and light validation continued on the workstation. The Python driver paused between requests for heavier local tests. The codec worker completed its timed operations and waited on untimed I/O. The timers exclude those waits. Treat small timing differences as provisional.

使用上述提交的程序与脚本副本，未在测试中途更换版本。归档和单图分别于当地时间 15:10 和 15:26 开始，串行执行，各测一轮，无逐图预热。测试期间工作机仍有开发和轻量验证活动。另做高负载本地验收时，Python 驱动暂停送入下一张图，编解码程序完成计时中的操作后在计时区间外等待读写。接近的耗时需要复测后再判断。

The tested revision predates the MGD1 five-row buffer and the Archive PNG memory and progress improvements. Its peak working sets and timings describe that build. See the [later paired measurements](../2026-12-30-windows-gpu/) for CPU, Intel and NVIDIA comparisons after the changes.

本轮开始时尚未引入 MGD1 五行缓存和 Archive 的 PNG 内存及进度改进。表格中的峰值工作集和耗时对应本轮固定版本。改进后的 CPU、Intel 和 NVIDIA 同机对照见[单独记录](../2026-12-30-windows-gpu/README.zh-CN.md)。

## Reproduce · 复测

Use the [Windows build](../../docs/WINDOWS.md) and [worker and input setup](../../docs/BENCHMARK.md) in a clean checkout of the measured revision. In the commands below, the executable paths refer to that build. The recorded run used copies of the same binaries, the same input tar and a local scratch folder on the same volume.

在上表所列提交中编译 x64 及测试程序，按复测指南下载并核对数据包。下面的命令直接引用构建目录，实测使用这些程序和脚本的固定副本。新建目录以保存每次输出，并在同一磁盘上使用临时工作目录。

~~~powershell
$env:PYTHONUTF8 = "1"
$env:MICA_GPU = "nvidia"
$env:SHPACK_PROGRESS = "0"
$run = New-Item -ItemType Directory -Path ("build/benchmarks/win-" + (Get-Date -Format yyyyMMdd-HHmmss))
$tar = "build/benchmarks/qoi_benchmark_suite.tar"
.\build\windows-x64\bin\shpack.exe --devices
python -B -u scripts/benchmark-archive.py $tar --shpack build/windows-x64/bin/shpack.exe --all --jobs 5 --budget 60 --json "$run/archive.json"
python -B -u scripts/benchmark-images.py $tar --worker build/windows-x64/bin/mica-bench.exe --all --csv "$run/trials.csv" --json "$run/images.json"
~~~

The [CSV exporter](../../scripts/benchmarks/record.py) was added after this run. It operates on the two JSON reports and checks that both refer to the same source manifest. Both machines exclude the same five files, comprising one 16-bit image, three images with invalid endings or checksums and one image taller than the WebP limit. See [the original M4 notes](../2026-12-30-macos-m4/method.md) for the different candidate rotation used on that machine.

[CSV 导出工具](../../scripts/benchmarks/record.py)在实测之后加入。它读取两份 JSON，核对清单和分组总计。两端排除的是相同的五张图片，包括一张 16 位图、三张结尾或校验异常的图和一张单边超过 WebP 上限的图。M4 首批图片的候选轮换顺序与本轮不同，详见 [M4 记录](../2026-12-30-macos-m4/method.md)。

## What the numbers include · 统计范围

- **Image modes** load each PNG once and pass the same straight RGB or RGBA bytes to each candidate. Encoding and decoding are timed separately in memory. The input conversion, process startup, independent pixel comparisons and histograms are outside the timers. The complete encoded stream counts toward size. All 39,802 lossless trials check every channel, including RGB under zero alpha. The other 2,127 measurements are a lossy JPEG control on the opaque subset.
- **GPU use** was confirmed for the worker process using the Windows GPU engine counters and adapter identifier. The historical `metalfit` label maps to Direct3D 11 on Windows. VIV1, HUE1 and MGD1 can train on the GPU with CPU decoding. Standard PNG, JPEG XL, WebP and JPEG references use the linked CPU libraries. A mode comparison combines all of its algorithmic and hardware differences.
- **Archive** uses five parallel image jobs, default GPU eligibility and a 60-second allowance for additional Maximum trials. Optional GPU Zstandard matching was off. The timers include CLI startup, disk I/O and built-in checks. Additional verification and comparisons against every original path and SHA-256 are untimed. Peak memory is the child process's peak working set. The `kind_*` columns account for files. A `codec_*` count can include an inner stream and should not be added to those file counts.
- **Aggregation** uses arithmetic mean time per image, the nearest-rank P95 and H₀ of the pooled output-byte histogram. The lossless Pareto frontier compares total output bytes, mean encode time and mean decode time before rounding, with at least one strict improvement needed for dominance. JPEG PSNR uses the combined RGB squared error and pixel count.

单图对照为相同的非预乘像素，计入完整码流的封装及校验，排除输入转换、进程启动、独立像素比对和直方图。39,802 次无损测试逐通道检查，含零透明度位置的 RGB，另有 2,127 次 JPEG 有损参考。编码和解码分别取每张平均值，P95 为升序排名向上取整，H₀ 用合并后的字节直方图计算。帕累托判断使用未舍入的总体积、平均编码时间和平均解码时间。

Windows 通过进程的显卡引擎计数和适配器标识确认使用了 RTX 5060。CSV 保留旧名称 `metalfit`，实际调用 Direct3D 11。MGD1、VIV1 和 HUE1 可以用显卡逐图拟合，解码由 CPU 完成。标准格式对照走 CPU。归档开 5 个并行图片任务，允许默认 GPU 选优，极致优化另有 60 秒试压，未启用 GPU Zstandard。归档时间包含进程启动、读写和内部校验，额外验证及逐文件路径、SHA-256 复核在计时外。峰值为子进程峰值工作集。归档表的 `kind_*` 为文件分类，`codec_*` 可能包含内部码流，两者不能相加。
