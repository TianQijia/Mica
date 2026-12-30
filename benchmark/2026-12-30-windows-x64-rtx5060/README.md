# QOI · Windows x64 · RTX 5060 · 2026-12-30

[中文](README.zh-CN.md) · [All runs](../) · [Hardware and method](method.md)

**Core Ultra 7 265 · GeForce RTX 5060 · Windows 11 · 32 GiB · one pass**

This run uses the same 2,843 PNGs in 13 groups as the [Apple M4 report](../2026-12-30-macos-m4/). The 1,278,278,638 input pixels occupy 1,128,850,607 bytes on disk. Input manifest, paths, pixel counts and group sizes match. The Windows executables were built from [5d306a2](https://github.com/TianQijia/Mica/tree/5d306a2) before the 1.2.0 version bump.

## Lossless images

Each of the 14 modes passed every pixel comparison, including RGB under zero alpha. Times are per-image means in memory. Sizes include each standard file or the complete SHC stream with any alpha data. Lower bpp means less space. H₀ describes byte frequencies in bits per byte. ◆ marks the Pareto frontier for size, encode time and decode time.

| Format or SHC mode | Encode ms | Decode ms | KiB/image | Total MiB | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|
| PNG · libpng | 65.627 | 4.783 | 383.28 | 1,064.12 | 6.983 | 7.99393 |
| ◆ JPEG XL e1 | 1.408 | 2.705 | 341.49 | 948.09 | 6.222 | 7.89824 |
| ◆ JPEG XL e3 | 17.940 | 6.733 | 288.41 | 800.74 | 5.255 | 7.99983 |
| ◆ JPEG XL e7 | 75.841 | 9.686 | 253.39 | 703.52 | 4.617 | 7.99967 |
| ◆ WebP z4 | 83.730 | 3.961 | 273.42 | 759.12 | 4.982 | 7.99596 |
| ◆ VIV1 | 18.100 | 9.000 | 259.51 | 720.50 | 4.728 | 7.99394 |
| ◆ HUE1 | 17.715 | 9.557 | 258.77 | 718.45 | 4.715 | 7.99379 |
| ◆ MGD1 | 26.018 | 13.768 | 254.30 | 706.04 | 4.633 | 7.99393 |
| ◆ TUR1 | 14.525 | 10.165 | 261.16 | 725.07 | 4.758 | 7.99990 |
| QCH1 Fast | 51.680 | 47.804 | 255.55 | 709.51 | 4.656 | 7.99988 |
| ◆ QCH1 Balanced | 101.679 | 100.880 | 251.01 | 696.89 | 4.573 | 7.99989 |
| QCH1 Fine | 234.943 | 234.839 | 248.61 | 690.23 | 4.530 | 7.99989 |
| ◆ SHC Archive | 202.809 | 179.768 | 242.67 | 673.75 | 4.421 | 7.99990 |
| CHR1 | 1093.561 | 1110.111 | 245.69 | 682.13 | 4.476 | 7.99990 |

The smallest total was **SHC Archive** at 673.75 MiB. The standalone **JPEG XL e1** reference had the lowest mean encode and decode times. Studio’s single-image `archive` mode selected QCH1 Fine on 1,500 images and FUS1 on 1,343. The [716 transparent images](../2026-12-30-comparison.md) occupied 177.22 MiB in this mode, down from 286.57 MiB in the original PNGs.

## GPU training on Windows and Mac

The following figures cover the full encoder, including GPU fitting and CPU coding. Decoding uses the CPU. Both machines use the same input set, but different CPUs, GPU APIs and toolchains. These numbers describe each system. See the [matched CPU and GPU measurements](../2026-12-30-windows-gpu/) for a test on one Windows machine.

| Mode | Windows encode ms | M4 encode ms | Windows MiB | M4 MiB |
|---|---:|---:|---:|---:|
| VIV1 | 18.100 | 12.016 | 720.50 | 720.52 |
| HUE1 | 17.715 | 11.888 | 718.45 | 718.43 |
| MGD1 | 26.018 | 18.566 | 706.04 | 706.04 |

## Lossy JPEG reference

All rows below use the same 2,127 opaque images. JPEG q75 uses 4:2:0 chroma subsampling and reaches 32.79 dB RGB PSNR. It is excluded from the lossless frontier.

| Format or SHC mode | Encode ms | Decode ms | KiB/image | Total MiB | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|
| JPEG Q75 · 4:2:0 | 0.961 | 0.955 | 49.61 | 103.05 | 1.054 | 7.95404 |
| PNG · libpng | 62.881 | 4.194 | 373.40 | 775.62 | 7.932 | 7.99129 |
| JPEG XL e3 | 15.353 | 5.705 | 285.69 | 593.43 | 6.069 | 7.99983 |
| WebP z4 | 73.370 | 3.733 | 271.46 | 563.86 | 5.766 | 7.99536 |
| TUR1 | 12.806 | 9.400 | 258.48 | 536.91 | 5.491 | 7.99995 |
| MGD1 | 24.290 | 13.465 | 254.04 | 527.67 | 5.396 | 7.99434 |

## Mica Archive · original files

Each mode packs the full 1,076.56 MiB directory using five jobs. Pack and unpack times include startup, I/O and built-in checks. All three modes restored all 2,843 paths and file hashes. Sizes include the index and footer.

| Mode | Pack / unpack s | Pack / unpack ms per file | KiB/file | MiB | Saved | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|---:|
| Fast | 3.49 / 3.85 | 1.227 / 1.353 | 385.26 | 1,069.63 | 0.64% | 7.019 | 7.99464 |
| Balanced | 216.79 / 107.16 | 76.252 / 37.694 | 314.58 | 873.38 | 18.87% | 5.731 | 7.99478 |
| Maximum · 60 s extra trials | 283.46 / 109.61 | 99.704 / 38.553 | 308.87 | 857.53 | 20.35% | 5.627 | 7.99474 |

Fast directly stored or Zstandard-compressed ordinary input. Balanced kept 1,258 entries as raw data and 248 as Zstandard. Maximum kept 1,255 and 239 respectively. Each archive included two aliases. These storage choices all passed byte comparisons.

[Image metrics and P95](images.csv) · [Group results](groups.csv) · [Archive details and peak memory](archive.csv) · [Reproduce](method.md)
