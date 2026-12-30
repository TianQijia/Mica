## QOI · sample · Darwin arm64 · CPU

Commit `f530f10bed7ffc2d8a35951b2a48e0f102a33558` · 13 PNGs · 13,303,577 pixels · 13 groups

Manifest SHA-256 `765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`

One pass per mode. The full run uses separate runners for the three mode groups.
Runner CPUs and load can vary. Treat small timing differences as provisional.
GPU training is excluded. ◆ marks the lossless frontier for this CPU selection.
单轮 CPU 实测，完整测试分三组机器运行。◆ 仅比较本次纳入的无损编码器。

| Job | Processor | Cores | Memory GiB |
|---|---|---:|---:|
| sample | Apple M1 (Virtual) | 3 | 7.0 |

### Lossless images · 无损单图

| Mode | MiB | bpp | Encode ms | Decode ms |
|---|---:|---:|---:|---:|
| PNG · libpng | 10.36 | 6.533 | 145.918 | 8.912 |
| JPEG XL e1 | 8.10 | 5.107 | 3.590 | 11.839 |
| ◆ JPEG XL e3 | 6.81 | 4.294 | 58.461 | 37.710 |
| JPEG XL e7 | 6.19 | 3.905 | 414.801 | 67.449 |
| ◆ WebP z4 | 7.01 | 4.420 | 333.655 | 13.649 |
| ◆ SHC JXL1 e1 | 8.08 | 5.093 | 2.659 | 8.842 |
| SHC JXL1 e3 | 6.82 | 4.300 | 71.994 | 43.457 |
| SHC JXL1 e7 | 6.21 | 3.914 | 369.810 | 68.825 |
| SHC WBP1 | 7.02 | 4.428 | 353.480 | 13.865 |
| TUR1 | 6.36 | 4.009 | 61.275 | 60.098 |
| ◆ SPD1 | 6.06 | 3.821 | 56.296 | 51.006 |
| FUS1 | 6.07 | 3.826 | 82.401 | 56.276 |
| ◆ SHC Archive | 5.85 | 3.689 | 915.908 | 817.092 |
| ◆ QCH1 Balanced | 5.88 | 3.705 | 446.500 | 467.773 |
| ◆ QCH1 Fine | 5.85 | 3.690 | 813.074 | 874.417 |
| ◆ QCH1 Fast | 6.01 | 3.789 | 217.476 | 242.762 |
| FIT1 | 6.15 | 3.876 | 90.201 | 60.809 |
| PRI1 | 6.20 | 3.907 | 233.436 | 72.824 |
| PRO1 | 6.13 | 3.865 | 270.869 | 66.790 |
| DIC1 | 6.07 | 3.826 | 96.209 | 58.549 |
| ◆ CHR1 | 5.78 | 3.642 | 3462.127 | 3450.251 |

### Archive · 原文件归档

| Mode | MiB | Saved | Pack s | Unpack s | Verified |
|---|---:|---:|---:|---:|---:|
| fast | 12.56 | 0.82% | 0.08 | 0.05 | 13 |
| balanced | 7.34 | 42.05% | 3.87 | 2.23 | 13 |
| max | 6.99 | 44.85% | 37.05 | 8.89 | 13 |
