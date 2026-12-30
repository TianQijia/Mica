## QOI · sample · Windows AMD64 · CPU

Commit `12dc1b8f96e26757eecfc9cac6bed9262ae54623` · 13 PNGs · 13,303,577 pixels · 13 groups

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
| PNG · libpng | 10.36 | 6.533 | 174.765 | 14.137 |
| ◆ JPEG XL e1 | 8.10 | 5.107 | 3.786 | 11.648 |
| JPEG XL e3 | 6.81 | 4.294 | 100.274 | 77.802 |
| JPEG XL e7 | 6.19 | 3.905 | 495.412 | 92.762 |
| ◆ WebP z4 | 7.01 | 4.420 | 283.407 | 12.295 |
| TUR1 | 6.36 | 4.009 | 108.376 | 105.205 |
| ◆ SHC Archive | 5.85 | 3.691 | 1330.607 | 1208.903 |
| ◆ QCH1 Balanced | 5.88 | 3.705 | 574.407 | 558.294 |
| ◆ QCH1 Fine | 5.85 | 3.690 | 1223.380 | 1222.068 |
| ◆ QCH1 Fast | 6.01 | 3.789 | 288.755 | 281.593 |
| ◆ SPD1 | 6.06 | 3.821 | 84.972 | 71.121 |
| FUS1 | 6.07 | 3.826 | 121.132 | 74.446 |
| ◆ CHR1 | 5.78 | 3.642 | 4704.623 | 4642.399 |

### Archive · 原文件归档

| Mode | MiB | Saved | Pack s | Unpack s | Verified |
|---|---:|---:|---:|---:|---:|
| fast | 12.56 | 0.82% | 0.07 | 0.06 | 13 |
| balanced | 7.19 | 43.26% | 3.98 | 2.19 | 13 |
| max | 7.14 | 43.64% | 14.00 | 2.13 | 13 |
