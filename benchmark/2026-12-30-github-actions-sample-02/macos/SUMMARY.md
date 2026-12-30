## QOI · sample · Darwin arm64 · CPU

Commit `12dc1b8f96e26757eecfc9cac6bed9262ae54623` · 13 PNGs · 13,303,577 pixels · 13 groups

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
| ◆ PNG · libpng | 10.36 | 6.533 | 202.523 | 11.385 |
| ◆ JPEG XL e1 | 8.10 | 5.107 | 7.295 | 16.586 |
| ◆ JPEG XL e3 | 6.81 | 4.294 | 110.447 | 57.827 |
| JPEG XL e7 | 6.19 | 3.905 | 544.472 | 114.570 |
| ◆ WebP z4 | 7.01 | 4.420 | 438.431 | 16.252 |
| ◆ TUR1 | 6.36 | 4.009 | 82.161 | 79.451 |
| ◆ SHC Archive | 5.85 | 3.691 | 1333.883 | 1137.391 |
| ◆ QCH1 Balanced | 5.88 | 3.705 | 660.006 | 618.642 |
| ◆ QCH1 Fine | 5.85 | 3.690 | 1166.491 | 1139.299 |
| ◆ QCH1 Fast | 6.01 | 3.789 | 356.260 | 345.022 |
| ◆ SPD1 | 6.06 | 3.821 | 94.362 | 73.160 |
| ◆ FUS1 | 6.07 | 3.826 | 128.318 | 69.602 |
| ◆ CHR1 | 5.78 | 3.642 | 5197.590 | 4900.890 |

### Archive · 原文件归档

| Mode | MiB | Saved | Pack s | Unpack s | Verified |
|---|---:|---:|---:|---:|---:|
| fast | 12.56 | 0.82% | 0.11 | 0.05 | 13 |
| balanced | 7.18 | 43.28% | 5.20 | 2.66 | 13 |
| max | 7.14 | 43.64% | 18.04 | 3.28 | 13 |
