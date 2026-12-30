# QOI · Apple M4 · 2026-12-30

[中文](README.zh-CN.md) · [All runs](../) · [Environment, timing and PNG analysis](method.md)

**Mica 1.1.0 · Apple M4 · 32 GiB · macOS 26.5.2 · one pass**

The [QOI Benchmark Suite](https://qoiformat.org/benchmark/) is our standard image corpus. Its [source tar](https://qoiformat.org/benchmark/qoi_benchmark_suite.tar) contains 2,848 PNGs in 13 groups. The lossless image and archive tests use the same **2,843 images** (1,278,278,638 pixels). We excluded three files with invalid endings or checksums, one 16-bit image and one image too tall for WebP.

**bpp** is total output bits divided by total pixels. Lower means less space. **H₀** is the zero-order entropy of the output bytes in bits per byte. It describes byte frequencies and does not rank compression quality.

## Lossless images

Mean time per image in each codec’s native memory layout. All 14 lossless modes reproduced every pixel, including hidden RGB. Studio entries are limited to the nine modes on its earlier illustration frontier. Standard formats use complete files. Studio rows include SHC headers, checksums and alpha. **◆** marks the Pareto frontier for total size, mean encode time and mean decode time in this run. Close times may change across runs.

| Format or SHC mode | Encode ms | Decode ms | KiB/image | Total MiB | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|
| PNG · libpng | 52.029 | 2.671 | 383.28 | 1,064.12 | 6.983 | 7.99393 |
| ◆ JPEG XL e1 | 0.554 | 1.873 | 341.49 | 948.09 | 6.222 | 7.89824 |
| ◆ JPEG XL e3 | 10.982 | 5.663 | 288.41 | 800.74 | 5.255 | 7.99983 |
| ◆ JPEG XL e7 | 68.650 | 9.028 | 253.39 | 703.52 | 4.617 | 7.99967 |
| ◆ WebP z4 | 83.210 | 3.424 | 273.42 | 759.12 | 4.982 | 7.99596 |
| ◆ VIV1 | 12.016 | 8.393 | 259.52 | 720.52 | 4.728 | 7.99393 |
| ◆ HUE1 | 11.888 | 8.486 | 258.77 | 718.43 | 4.715 | 7.99380 |
| ◆ MGD1 | 18.566 | 11.558 | 254.30 | 706.04 | 4.633 | 7.99393 |
| ◆ TUR1 | 9.893 | 9.020 | 261.16 | 725.07 | 4.758 | 7.99990 |
| QCH1 Fast | 53.050 | 52.002 | 255.55 | 709.51 | 4.656 | 7.99988 |
| ◆ QCH1 Balanced | 108.487 | 108.543 | 251.01 | 696.89 | 4.573 | 7.99989 |
| QCH1 Fine | 234.052 | 234.858 | 248.61 | 690.23 | 4.530 | 7.99989 |
| ◆ SHC Archive | 198.178 | 182.986 | 242.67 | 673.75 | 4.421 | 7.99990 |
| CHR1 | 975.462 | 963.863 | 245.69 | 682.13 | 4.476 | 7.99990 |

**When size is close.** JPEG XL e7 and MGD1 finished within 0.36% of one another. MGD1 encoded 3.70× as fast, while JPEG XL e7 decoded 1.28× as fast. The smallest overall was Studio’s single-image `archive` mode. It stored 1,500 images as QCH1 Fine and 1,343 as FUS1.

## Ordinary JPEG · lossy reference

These rows cover the same **2,127 opaque images**. JPEG quality 75 with 4:2:0 subsampling reached 32.79 dB RGB PSNR. It is excluded from the lossless comparison.

| Format or SHC mode | Encode ms | Decode ms | KiB/image | Total MiB | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|
| JPEG Q75 · 4:2:0 | 0.567 | 0.574 | 49.61 | 103.05 | 1.054 | 7.95404 |
| PNG · libpng | 48.488 | 2.463 | 373.40 | 775.62 | 7.932 | 7.99129 |
| JPEG XL e3 | 9.144 | 4.550 | 285.69 | 593.43 | 6.069 | 7.99983 |
| WebP z4 | 72.853 | 3.285 | 271.46 | 563.86 | 5.766 | 7.99536 |
| TUR1 | 8.703 | 8.620 | 258.48 | 536.91 | 5.491 | 7.99995 |
| MGD1 | 18.164 | 11.502 | 254.04 | 527.67 | 5.396 | 7.99434 |

## Mica Archive · byte-exact SHPACK

The original PNGs total **1,076.56 MiB**. Each mode packed one folder tree. After extraction, all 2,843 file paths and SHA-256 hashes matched the originals. The sizes include the index and footer. Times include CLI startup, I/O and built-in checks, with five image tasks. Per-image times divide wall time by file count.

| SHPACK mode | Pack / unpack s | Pack / unpack ms per file | KiB/file | MiB | Saved | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|---:|
| Fast | 1.77 / 1.13 | 0.621 / 0.396 | 385.26 | 1,069.63 | 0.64% | 7.019 | 7.99464 |
| Balanced | 181.64 / 107.36 | 63.889 / 37.761 | 315.01 | 874.58 | 18.76% | 5.739 | 7.99476 |
| Maximum · 60 s extra trials | 239.71 / 108.30 | 84.315 / 38.093 | 308.73 | 857.15 | 20.38% | 5.625 | 7.99489 |

[Reproduce on another Mac](../../docs/BENCHMARK.md) · [Image results and P95](images.csv) · [All groups](groups.csv) · [Archive results](archive.csv)
