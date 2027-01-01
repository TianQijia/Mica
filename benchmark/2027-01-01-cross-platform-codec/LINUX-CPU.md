# Linux Debian 13 native CPU sample / Linux 原生 CPU 小样本

This is an actual scalar CPU measurement on the C integration head `7e22e2c` with focused POSIX path/rollback and GCC channel-bound fixes. It precedes the subsequent SIMD and backend-selector optimization. The cloud host was an Intel Xeon Platinum 8573C, 9 logical CPUs, 9.7 GiB physical memory, Debian 13 x86-64, GCC 14.2 Release, pinned static codec dependencies; no GPU or NVIDIA driver available. All trials ran sequentially on the same executor. It is a small matched 13-PNG QOI sample, not a complete QOI corpus measurement.

真实测量基于 C 整合提交及 POSIX 路径／回滚修复与 GCC 通道边界防御，先于后续 SIMD 优化。Debian 13 云电脑无 GPU 驱动，故不声称真实 Linux CUDA 运行速度。仅 13 张 QOI 指定小样本（13,280,833 B）；不运行完整 QOI。每档顺序执行 3 次，比较中位数，峰值采用 GNU time 的实际子进程 RSS。全部还原通过原件／RGBA 像素哈希校验。

## Pixel mode (per-file CLI)
Includes process start, disk read/write and codec; separate verify is not added to pack. Legacy SPD1 is its unmodified fixed CPU codec. New GSC1 uses explicit per-image worker count. Equal dimensions and normalized straight RGBA hashes verified; file bytes need not be preserved in this mode.

| Mode | Pack (s) | Verify (s) | Unpack (s) | Encoded bytes | Pack peak RSS (MB) | Unpack peak RSS (MB) |
|---|---:|---:|---:|---:|---:|---:|
| Legacy SPD1, per file | 3.867 | 1.575 | 2.668 | 6,353,739 | 84.2 | 59.3 |
| SPD2 CPU, 1 job | 6.170 | 2.827 | 3.705 | 6,711,432 | 110.0 | 81.6 |
| SPD2 CPU, 4 jobs | 3.444 | 1.140 | 2.895 | 6,711,432 | 110.8 | 82.1 |

With four workers, SPD2 pack is ~1.79× its one-worker speed, and ~1.12× the legacy per-file pack speed; unpack remains slightly slower than SPD1. Encoded bytes grow by 5.63%. CPU memory is not yet lower on this sample. These values are not GPU acceleration measurements.

## Archive mode (exact originals)
SHPACK1 fixed SPD1 independent CPU archive and GSA1 native CPU archive, same original PNG manifest and directory tree. Both verify every original byte. Legacy output has 8 actual SPD1 image streams and 5 retained/compressed originals; GSA1 has 9 reconstructible PNG recipe entries and 4 stored originals. It is a real end-to-end archive comparison, not an isolated predictor microbenchmark.

| Mode | Pack (s) | Verify (s) | Unpack (s) | Encoded bytes | Pack peak RSS (MB) | Unpack peak RSS (MB) |
|---|---:|---:|---:|---:|---:|---:|
| Legacy SHPACK1 SPD1, 1 job | 8.574 | 5.662 | 5.947 | 7,526,875 | 105.4 | 105.8 |
| Legacy SHPACK1 SPD1, 4 jobs | 6.398 | 3.075 | 3.450 | 7,526,875 | 123.9 | 95.6 |
| GSA1 SPD2 CPU, 1 job | 8.985 | 4.804 | 3.962 | 7,701,964 | 150.6 | 129.0 |
| GSA1 SPD2 CPU, 4 jobs | 6.109 | 2.646 | 2.938 | 7,701,964 | 152.7 | 129.4 |

Compared to the already-multithreaded legacy four-job baseline, GSA1 CPU pack throughput is ~4.7% higher and unpack throughput ~17.4% higher. GSA1 bytes grow by 2.33%; peak RSS increases. The CPU path is a genuine functional native implementation, not a claim of order-of-magnitude CPU performance. Real GPU results must be listed separately.

## Evidence / 证据

Raw per-run results and binary SHA: [linux-debian13-cpu.json](linux-debian13-cpu.json). Archive input manifest SHA-256 `bbd0bef325ff6184cef103eb4db882853d1ef56f1141eabe87d70d5f7cea2680`; pixel input+expected RGBA manifest SHA-256 `eb8335f289f175fc24af3ebe5efd9ff7501bded5aeec1badbe3f4be59f48af6d`. Raw fixture ZIP not committed. Benchmark procedures in [cross-platform validation](../../docs/CROSS_PLATFORM_VALIDATION.md). Linux CUDA module build/no-driver startup was separately verified; native Linux GPU runtime requires an actually accessible device (WSL2 real CUDA tests distinguish from bare-metal Linux).
