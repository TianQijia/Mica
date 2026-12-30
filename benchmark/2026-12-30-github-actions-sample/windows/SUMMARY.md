## QOI · sample · Windows AMD64 · CPU

Commit `cfd2377f37e6a2eb8fa96e8da48541a1b53768e0` · 13 PNGs · 13,303,577 pixels · 13 groups

Manifest SHA-256 `765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`

One pass per mode. The full run uses separate runners for the three mode groups.
Runner CPUs and load can vary. Treat small timing differences as provisional.
GPU training is excluded. ◆ marks the lossless frontier for this CPU selection.
单轮 CPU 实测，完整测试分三组机器运行。◆ 仅比较本次纳入的无损编码器。

| Job | Processor | Cores | Memory GiB |
|---|---|---:|---:|
| sample | INTEL(R) XEON(R) PLATINUM 8573C | 4 | 16.0 |

### Lossless images · 无损单图

| Mode | MiB | bpp | Encode ms | Decode ms |
|---|---:|---:|---:|---:|
| PNG · libpng | 10.36 | 6.533 | 181.775 | 15.953 |
| ◆ JPEG XL e1 | 8.10 | 5.107 | 4.512 | 12.530 |
| ◆ JPEG XL e3 | 6.81 | 4.294 | 88.379 | 53.669 |
| ◆ JPEG XL e7 | 6.19 | 3.905 | 428.135 | 72.351 |
| ◆ WebP z4 | 7.01 | 4.420 | 314.009 | 14.001 |
| ◆ TUR1 | 6.36 | 4.009 | 95.199 | 81.973 |
| ◆ SHC Archive | 5.85 | 3.691 | 1150.433 | 1012.908 |
| ◆ QCH1 Balanced | 5.88 | 3.705 | 509.323 | 505.700 |
| ◆ QCH1 Fine | 5.85 | 3.690 | 1049.688 | 1033.428 |
| ◆ QCH1 Fast | 6.01 | 3.789 | 266.236 | 261.679 |
| ◆ CHR1 | 5.78 | 3.642 | 4164.193 | 4203.093 |

### Archive · 原文件归档

| Mode | MiB | Saved | Pack s | Unpack s | Verified |
|---|---:|---:|---:|---:|---:|
| fast | 12.56 | 0.82% | 0.09 | 0.09 | 13 |
| balanced | 7.18 | 43.28% | 4.87 | 2.53 | 13 |
| max | 7.14 | 43.64% | 15.24 | 2.50 | 13 |
