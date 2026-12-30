## QOI · sample · Windows AMD64 · CPU

Commit `f530f10bed7ffc2d8a35951b2a48e0f102a33558` · 13 PNGs · 13,303,577 pixels · 13 groups

Manifest SHA-256 `765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`

One pass per mode. The full run uses separate runners for the three mode groups.
Runner CPUs and load can vary. Treat small timing differences as provisional.
GPU training is excluded. ◆ marks the lossless frontier for this CPU selection.
单轮 CPU 实测，完整测试分三组机器运行。◆ 仅比较本次纳入的无损编码器。

| Job | Processor | Cores | Memory GiB |
|---|---|---:|---:|
| sample | AMD EPYC 7763 64-Core Processor | 4 | 16.0 |

### Lossless images · 无损单图

| Mode | MiB | bpp | Encode ms | Decode ms |
|---|---:|---:|---:|---:|
| PNG · libpng | 10.36 | 6.533 | 170.059 | 13.257 |
| ◆ JPEG XL e1 | 8.10 | 5.107 | 3.139 | 9.414 |
| ◆ JPEG XL e3 | 6.81 | 4.294 | 79.926 | 56.455 |
| JPEG XL e7 | 6.19 | 3.905 | 391.896 | 72.056 |
| ◆ WebP z4 | 7.01 | 4.420 | 265.633 | 11.991 |
| ◆ SHC JXL1 e1 | 8.08 | 5.093 | 4.913 | 11.294 |
| ◆ SHC JXL1 e3 | 6.82 | 4.300 | 79.641 | 57.516 |
| SHC JXL1 e7 | 6.21 | 3.914 | 387.645 | 72.623 |
| SHC WBP1 | 7.02 | 4.428 | 308.289 | 13.184 |
| TUR1 | 6.36 | 4.009 | 85.963 | 81.464 |
| ◆ SPD1 | 6.06 | 3.821 | 80.303 | 68.372 |
| FUS1 | 6.07 | 3.826 | 117.084 | 73.068 |
| ◆ SHC Archive | 5.85 | 3.689 | 1318.378 | 1178.742 |
| ◆ QCH1 Balanced | 5.88 | 3.705 | 546.027 | 539.065 |
| ◆ QCH1 Fine | 5.85 | 3.690 | 1202.202 | 1201.061 |
| ◆ QCH1 Fast | 6.01 | 3.789 | 291.499 | 274.408 |
| FIT1 | 6.15 | 3.876 | 115.661 | 72.631 |
| PRI1 | 6.20 | 3.907 | 369.414 | 100.782 |
| PRO1 | 6.13 | 3.865 | 354.703 | 74.473 |
| DIC1 | 6.07 | 3.826 | 114.705 | 71.025 |
| ◆ CHR1 | 5.78 | 3.642 | 4554.268 | 4520.417 |

### Archive · 原文件归档

| Mode | MiB | Saved | Pack s | Unpack s | Verified |
|---|---:|---:|---:|---:|---:|
| fast | 12.56 | 0.82% | 0.07 | 0.06 | 13 |
| balanced | 7.18 | 43.29% | 3.95 | 2.44 | 13 |
| max | 6.99 | 44.85% | 52.15 | 12.45 | 13 |
