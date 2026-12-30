# CPU and GPU on Windows · 2026-12-30

[中文](README.zh-CN.md) · [All measurements](../) · [Full QOI run](../2026-12-30-windows-x64-rtx5060/)

**Core Ultra 7 265 · Intel Graphics · NVIDIA GeForce RTX 5060 · 32 GiB · Windows 11 x64**

Each adapter ran the same 13 images, the first eligible PNG by path in every QOI group. There are 13,303,577 pixels in total, with sizes ranging from 64 × 64 to 1,313 × 6,097. This is a small paired experiment. The full benchmark uses 2,843 images.

## Same codec, different device

PYM1 and PYF1 each run the same integer model on CPU and GPU. Each adapter had its own CPU baseline in the same process. Times are milliseconds per image. Ratios are CPU time divided by GPU time, so a value above 1 means the GPU mode was faster. Wins count images where the GPU median encode time was lower.

| Adapter | Mode | CPU encode | GPU encode | Ratio | GPU wins | CPU decode | GPU decode | Ratio |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| RTX 5060 | PYM1 | 1593.942 | 383.960 | 4.15× | 13/13 | 1597.451 | 397.584 | 4.02× |
| RTX 5060 | PYF1 | 274.553 | 165.084 | 1.66× | 12/13 | 283.377 | 179.402 | 1.58× |
| Intel Graphics | PYM1 | 2131.477 | 1206.742 | 1.77× | 11/13 | 2096.696 | 1234.720 | 1.70× |
| Intel Graphics | PYF1 | 338.553 | 764.107 | 0.44× | 0/13 | 331.326 | 759.200 | 0.44× |

Each trial decoded every pixel, including RGB under zero alpha. PYM1 and PYF1 outputs had equal sizes across all three devices for every input. A single 8.0-megapixel web screenshot contributes 60% of the tested pixels, so read the [per-image results](per-image.csv) alongside the means.

## GPU-trained modes

These modes use GPU model fitting and CPU decoding. Times include the whole encoder. There is no equivalent CPU training switch, so the table compares the two GPUs directly.

| Mode | RTX 5060 encode ms | Intel encode ms | Intel time / RTX time | RTX bpp | Intel bpp |
|---|---:|---:|---:|---:|---:|
| MGD1 | 46.994 | 61.602 | 1.31× | 3.7954 | 3.7954 |
| VIV1 | 32.721 | 39.681 | 1.21× | 3.8736 | 3.8737 |
| HUE1 | 33.188 | 78.055 | 2.35× | 3.8728 | 3.8728 |

## Method

Built from [50893d0](https://github.com/TianQijia/Mica/tree/50893d0) with the MGD1 five-row buffer, on the same machine and compiler as the full run. NVIDIA driver 32.0.15.9595, Intel driver 32.0.101.8531. One warm-up followed by three measured rounds per mode and image. Modes rotate across inputs and rounds. Each cell averages the 13 per-image medians. All 546 measured round trips passed.

The timers exclude input decoding, process startup, device selection and loading the fixed model. GPU results include per-image transfers, dispatches and CPU work. Launching a new process for one photo adds overhead. For reproducibility, the historical CSV names `metal`, `fastmetal` and `metalfit` mean `gpu`, `fastgpu` and `gpufit` via Direct3D 11.

Manifest SHA-256 · 清单摘要　`765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`

[NVIDIA CSV](nvidia.csv) · [Intel CSV](intel.csv) · [Commands · 复测命令](../../docs/BENCHMARK.md)
