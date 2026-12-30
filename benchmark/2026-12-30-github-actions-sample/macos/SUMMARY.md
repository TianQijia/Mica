## QOI · sample · Darwin arm64 · CPU

Commit `cfd2377f37e6a2eb8fa96e8da48541a1b53768e0` · 13 PNGs · 13,303,577 pixels · 13 groups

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
| ◆ PNG · libpng | 10.36 | 6.533 | 180.876 | 11.732 |
| ◆ JPEG XL e1 | 8.10 | 5.107 | 5.209 | 15.884 |
| ◆ JPEG XL e3 | 6.81 | 4.294 | 80.416 | 46.417 |
| ◆ JPEG XL e7 | 6.19 | 3.905 | 477.455 | 70.884 |
| ◆ WebP z4 | 7.01 | 4.420 | 466.515 | 18.418 |
| ◆ TUR1 | 6.36 | 4.009 | 71.642 | 78.339 |
| ◆ SHC Archive | 5.85 | 3.691 | 1069.473 | 938.174 |
| ◆ QCH1 Balanced | 5.88 | 3.705 | 513.162 | 527.846 |
| ◆ QCH1 Fine | 5.85 | 3.690 | 951.318 | 944.790 |
| ◆ QCH1 Fast | 6.01 | 3.789 | 260.604 | 255.511 |
| ◆ CHR1 | 5.78 | 3.642 | 4308.603 | 4572.008 |

### Archive · 原文件归档

| Mode | MiB | Saved | Pack s | Unpack s | Verified |
|---|---:|---:|---:|---:|---:|
| fast | 12.56 | 0.82% | 0.12 | 0.06 | 13 |
| balanced | 7.19 | 43.26% | 4.43 | 2.34 | 13 |
| max | 7.14 | 43.64% | 15.74 | 2.44 | 13 |
