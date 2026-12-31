# Windows x64 · NVIDIA CLI · 2026-12-31

[复测命令](../../docs/CUDA.md#复测) · [分组数据](images.csv) · [完整归档](archive.csv) · [冷启动样本](cold-start.csv) · [全部基准](../)

本机使用 Intel Core Ultra 7 265、32 GiB 内存、GeForce RTX 5060、驱动 595.95 和 Windows x64 10.0.26200。CUDA 预览版的单图和归档使用同一套 GSC1 核心。`--fast` 只影响编码选择，两档用相同命令解包。

## 单图像素往返

用项目 `benchmark-images.py` 在一个进程中比较四档。每张预热一次并轮换顺序实测三次，各取中位数，对 2,843 张等权平均。计时包含完整帧、透明度、校验、主机与 GPU 双向传输和同步。建上下文、读写 PNG、直方图和最终逐像素比对在计时外。34,116 条计时记录均通过逐字节像素比对，包含透明处的 RGB。分组表另列 P95。

| 档位 | 总字节 | 比原 PNG 节省 | 编码 ms/张 | 解码 ms/张 |
|---|---:|---:|---:|---:|
| CPU SPD1 | 731,621,078 | 35.19% | 15.92209 | 8.61336 |
| CPU TUR1 | 760,286,778 | 32.65% | 14.40719 | 9.81409 |
| GSC1 默认 | 753,055,439 | 33.29% | 0.96762 | 0.75221 |
| GSC1 快速 | 775,466,077 | 31.30% | 0.66992 | 0.45821 |

对照时用旧档耗时除以新档耗时。为避免用体积换取过高的速度倍数，本次约定输出至多增加 3%，相对原 PNG 的节省率至多下降 2 个百分点。体积变小时不惩罚。下表同时列出两个 CPU 参照。

| 新档与参照 | 字节变化 | 编码提速 | 解码提速 | 体积符合约定 |
|---|---:|---:|---:|---|
| 默认 / SPD1 | +2.93% | 16.45× | 11.45× | 是 |
| 默认 / TUR1 | −0.95% | 14.89× | 13.05× | 是 |
| 快速 / TUR1 | +2.00% | 21.51× | 21.42× | 是 |
| 快速 / SPD1 | +5.99% | 23.77× | 18.80× | 否 |

### 每张图启动一个进程

在同一台机器上用 `benchmark_qoi.py --per-group 1` 抽取每组按路径排序的第一张，共 13 张、13,280,833 B。每次调用独立进程，计入初始化、PNG 读写和文件发布。另运行 `verify` 并核对直通 RGBA。单轮合计结果如下。

| 档位 | 字节 | 打包 s | 解包 s | 峰值工作集 B，打包 / 解包 |
|---|---:|---:|---:|---:|
| SPD1 | 6,353,739 | 1.0934 | 0.8968 | 78,159,872 / 60,469,248 |
| GSC1 默认 | 6,696,933 | 2.0569 | 1.7331 | 147,742,720 / 166,813,696 |
| GSC1 快速 | 6,741,949 | 2.0418 | 1.7234 | 147,693,568 / 166,772,736 |

在这些短任务上 CPU 更快。工作集是 Windows 进程的峰值，显存另计。此组只能说明样本，无法外推到全量数据。

## 完整文件归档

`benchmark-archive.py` 使用 5 个作业和独立进程。打包包括原始文件读取、目录、配方、散列、写盘、重新打开、内容核验与发布。解包包括读取、重建、SHA-256 和写出。另执行 `verify`、索引检查和解包后的路径、长度、SHA-256 核对。每轮 2,843 个文件全部一致。CPU 使用已发布的 [v1.3.0 x64](https://github.com/TianQijia/Mica/releases/tag/v1.3.0) 及 `--cpu` 单轮基线。CUDA 两档交替测三轮，主表列均值，逐轮时间与峰值工作集见 [archive.csv](archive.csv)。未主动清磁盘缓存。

| 归档 | 总字节 | 节省 | 打包 s | 解包 s | 对 CPU Balanced 打包 / 解包 |
|---|---:|---:|---:|---:|---:|
| SHPACK1 CPU Fast | 1,121,591,383 | 0.64% | 4.2410 | 1.4477 | 体积差距大 |
| SHPACK1 CPU Balanced | 908,632,958 | 19.51% | 176.6371 | 87.6921 | 基准 |
| GSA1 默认 | 878,356,660 | 22.19% | 12.7042 | 4.9474 | 13.90× / 17.72× |
| GSA1 快速 | 930,672,273 | 17.56% | 8.1351 | 2.9158 | 21.71× / 30.07× |

默认档比 CPU Balanced 小 3.33%，快速档大 2.43%，快速档节省率下降 1.95 个百分点。快速打包三次分别落在 7.21–9.55 秒之间，20 倍是均值结果，单次有波动。CPU Fast 存入 2,537 个原件，另有 304 个 Zstd 条目和 2 个重复文件引用，仍是绝对用时最少的一档。

CUDA 默认档用像素帧与配方重建 1,086 个 PNG，直接保留 1,749 个原件，另有 8 个文件进入通用字节批。快速档的对应数量为 536、427、1,880。两个预设都不用跨图片图层或图块引用。CPU Balanced 的 49 个图层、54 个图块引用仍能用旧版阅读器解包。

## 复验依据

以下数据标识这次计时使用的具体构建。后续的源码目录整理和不同编译环境可能改变程序散列。只有 RTX 5060 上的运行成绩，无法由此推断其他设备的速度。

| 项目 | 记录 |
|---|---|
| 测量版本 | [9093014](https://github.com/TianQijia/Mica/tree/9093014250b276ec99decbfd81be7ce9ced0e66b) · LLVM-MinGW x64 Release · NVRTC 12.9.86 · sm_120 |
| 运行环境 | Python 3.12.14 · Pillow 13.0.0 · `MICA_GPU=nvidia` |
| QOI 输入 | 13 组，沿用项目筛选规则，2,848 中选 2,843 张，共 1,278,278,638 像素、1,128,850,607 B |
| tar SHA-256 | `00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d` |
| 清单 SHA-256 | `019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b` |
| 单图 worker SHA-256 | `3505c6558b487d675b7fd7d4b5592f9983ff61589bc060e18e60768fee938189` |
| CUDA shc SHA-256 | `c72554866fadde309c9a6b8045f8773ff719c7199d0f5aaf1adec24ab3150324` |
| CUDA shpack SHA-256 | `d9c2850eed3a0936d4c7241229392fb07d67d3133cfa3bd3e8ec11860e214fc9` |
| v1.3.0 shpack SHA-256 | `b2793e3ef52c034b4f609c47f3ad341e9a163fb614621651ae85031126197fad` |

### English summary

The single-image benchmark rotates the CPU and CUDA modes in one process. It includes host/device copies, checksums and synchronization. With one warm-up and three timed passes per image, the fast preset encoded **21.51×** and decoded **21.42×** faster than TUR1 with 2.00% more output bytes. The default preset reached **16.45× / 11.45×** against SPD1 with 2.93% more bytes. Starting the CLI separately for each of 13 sample images favored the CPU.

For byte-exact archives, the fast preset produced 2.43% more bytes than CPU Balanced and reached **21.71× / 30.07×** on average. The CPU reference was measured once using the stable package. Each GPU preset ran three times. CPU Fast had the lowest elapsed time and saved only 0.64% of the input bytes. The results are specific to the tested hardware, build and corpus.
