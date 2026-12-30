# Windows x64 and Apple M4 · QOI 对照 · 2026-12-30

[Run index · 目录](README.md) · [Windows](2026-12-30-windows-x64-rtx5060/) · [Mac](2026-12-30-macos-m4/) · [CPU / GPU](2026-12-30-windows-gpu/)

The same 13 groups and input manifest were tested on both machines. **Win** is a Core Ultra 7 265 with GeForce RTX 5060. **M4** is an Apple silicon Mac. Size differences are Windows bytes minus Mac bytes, computed before rounding. Negative means Windows used less space.

两端输入清单相同。**差值**为 Windows 减去 Mac 的实际字节数，负数表示 Windows 更小。单图还原解码像素，归档还原原始文件，两种体积不可直接比较。

## Archive 1.4 · 首轮逐字节归档

The original files occupy 1,076.56 MiB. All 2,843 paths and SHA-256 values matched after extraction in all three modes. Each machine used five image jobs. Maximum allowed 60 seconds for additional trials. Timing-based automatic selection can choose different verified streams.

共 2,843 个文件，各档回读路径和 SHA-256 全部匹配。每端使用 5 个并行图片任务，极致优化另有 60 秒试压预算。自动选优会参考试压时间，最终方案可能不同。

| Mode · 档位 | Win MiB | M4 MiB | Δ B · 差值 | Win 节省 | M4 节省 | Win 打包 s | M4 打包 s |
|---|---:|---:|---:|---:|---:|---:|---:|
| Fast · 极致快速 | 1,069.63 | 1,069.63 | +0 | 0.64% | 0.64% | 3.49 | 1.77 |
| Balanced · 智能均衡 | 873.38 | 874.58 | -1,254,159 | 18.87% | 18.76% | 216.79 | 181.64 |
| Maximum · 极致优化 | 857.53 | 857.15 | +398,431 | 20.35% | 20.38% | 283.46 | 239.71 |

## SPD1 and FUS1 · 独立全量复测

Both machines ran `--all --modes speed fusion` in this order, using the same [worker source](https://github.com/TianQijia/Mica/tree/50893d038b93d7b7620d9ce32db2b3a0f9092e0f). All 5,686 pixel checks on each machine passed. Every group's output byte totals matched between platforms. Times are mean milliseconds per image. The [Windows report](2026-12-30-windows-x64-menu/speed-fusion.json) and [M4 report](2026-12-30-macos-m4-menu/speed-fusion.json) retain full precision.

两端都先测 SPD1，再测 FUS1，单轮无预热。每端各有 5,686 次逐像素校验，含全透明位置的 RGB。每个分组在两端的输出总字节数一致。表中耗时为每张的平均毫秒数。

| Mode · 档位 | MiB | Saved · 节省 | Win 编码 ms | M4 编码 ms | Win 解码 ms | M4 解码 ms |
|---|---:|---:|---:|---:|---:|---:|
| SPD1 | 697.73 | 35.19% | 17.004 | 10.883 | 8.967 | 8.736 |
| FUS1 | 700.43 | 34.94% | 23.145 | 15.010 | 9.770 | 8.895 |

Across all PNGs, SPD1 used 2,836,496 fewer bytes. On the 716 transparent images, FUS1 used 244,957 fewer bytes. Both modes run on the CPU.

全量 SPD1 比 FUS1 少 2,836,496 字节。单看 716 张透明图，FUS1 为 192,268,995 字节，比 SPD1 少 244,957 字节。两档都在 CPU 上运行。

## Transparent PNGs · 首轮透明图片

**716 PNGs** contain at least one pixel with alpha below 255. The original files total 300,490,201 bytes (286.57 MiB). All 14 lossless modes include alpha and preserve RGB even under zero alpha. The lossy JPEG control only includes opaque images. A negative saving means the output grew.

**716 张**至少含一个半透明或全透明像素的 PNG，14 档无损结果都包含透明度并校验隐藏 RGB。有损 JPEG 对照只用不透明图。节省比例按这批图片的原始 PNG 字节数计算，负数表示体积增大。

| Mode · 档位 | Win MiB | M4 MiB | Δ B · 差值 | Win 节省 | M4 节省 | Win 编码 ms | M4 编码 ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| PNG · libpng | 288.50 | 288.50 | +0 | -0.67% | -0.67% | 73.784 | 62.551 |
| JPEG XL e1 | 241.18 | 241.18 | -5 | 15.84% | 15.84% | 1.629 | 0.628 |
| JPEG XL e3 | 207.32 | 207.32 | -20 | 27.66% | 27.66% | 25.626 | 16.442 |
| JPEG XL e7 | 178.13 | 178.13 | -278 | 37.84% | 37.84% | 99.260 | 86.965 |
| WebP z4 | 195.26 | 195.26 | +0 | 31.86% | 31.86% | 114.505 | 113.977 |
| VIV1 | 181.87 | 181.87 | -1,412 | 36.54% | 36.54% | 22.853 | 15.406 |
| HUE1 | 181.30 | 181.30 | -1,524 | 36.73% | 36.73% | 22.249 | 14.998 |
| MGD1 | 178.37 | 178.37 | +639 | 37.76% | 37.76% | 31.152 | 19.762 |
| TUR1 | 188.16 | 188.16 | +0 | 34.34% | 34.34% | 19.632 | 13.428 |
| QCH1 Fast | 176.99 | 176.99 | +0 | 38.24% | 38.24% | 66.955 | 75.130 |
| QCH1 Balanced | 174.27 | 174.27 | +0 | 39.19% | 39.19% | 130.072 | 148.966 |
| QCH1 Fine | 172.66 | 172.66 | +0 | 39.75% | 39.75% | 289.489 | 302.257 |
| SHC Archive | 177.22 | 177.22 | +0 | 38.16% | 38.16% | 262.974 | 260.984 |
| CHR1 | 170.63 | 170.63 | +0 | 40.46% | 40.46% | 1495.212 | 1352.097 |

## All lossless images · 无损单图全量

Each entry measures all 2,843 images and 1,278,278,638 pixels. Encoding and decoding times are per-image means in milliseconds. The GPU-trained modes are VIV1, HUE1 and MGD1. Use the [paired device experiment](2026-12-30-windows-gpu/) to compare hardware within one Windows system.

所有档位都按整组 2,843 张图和 1,278,278,638 像素计算。耗时为每张平均毫秒数。VIV1、HUE1、MGD1 可用显卡拟合模型。比较 CPU、核显与独显时请参阅[同机对照](2026-12-30-windows-gpu/README.zh-CN.md)。

| Mode · 档位 | Win MiB | M4 MiB | Δ B · 差值 | Win 编码 ms | M4 编码 ms | Win 解码 ms | M4 解码 ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| PNG · libpng | 1,064.12 | 1,064.12 | +0 | 65.627 | 52.029 | 4.783 | 2.671 |
| JPEG XL e1 | 948.09 | 948.09 | -6 | 1.408 | 0.554 | 2.705 | 1.873 |
| JPEG XL e3 | 800.74 | 800.74 | -41 | 17.940 | 10.982 | 6.733 | 5.663 |
| JPEG XL e7 | 703.52 | 703.52 | -591 | 75.841 | 68.650 | 9.686 | 9.028 |
| WebP z4 | 759.12 | 759.12 | +0 | 83.730 | 83.210 | 3.961 | 3.424 |
| VIV1 | 720.50 | 720.52 | -15,075 | 18.100 | 12.016 | 9.000 | 8.393 |
| HUE1 | 718.45 | 718.43 | +22,181 | 17.715 | 11.888 | 9.557 | 8.486 |
| MGD1 | 706.04 | 706.04 | +897 | 26.018 | 18.566 | 13.768 | 11.558 |
| TUR1 | 725.07 | 725.07 | +0 | 14.525 | 9.893 | 10.165 | 9.020 |
| QCH1 Fast | 709.51 | 709.51 | +0 | 51.680 | 53.050 | 47.804 | 52.002 |
| QCH1 Balanced | 696.89 | 696.89 | +0 | 101.679 | 108.487 | 100.880 | 108.543 |
| QCH1 Fine | 690.23 | 690.23 | +0 | 234.943 | 234.052 | 234.839 | 234.858 |
| SHC Archive | 673.75 | 673.75 | +0 | 202.809 | 198.178 | 179.768 | 182.986 |
| CHR1 | 682.13 | 682.13 | +0 | 1093.561 | 975.462 | 1110.111 | 963.863 |

## Calculation · 计算口径

For each mode, subtract the opaque-subset byte total from the full-set total. The mean for transparent images is `(2843 × full_mean − 2127 × opaque_mean) / 716`. Windows results were also checked against every per-image trial. P95 and byte entropy cannot be reconstructed by subtracting the two aggregated values.

透明图片的总字节数用全量减去不透明子集，平均时间按上式用图片数加权反推。Windows 另与 716 张图的逐次记录核对。不能用两项统计量相减推算 P95 或字节熵。

Both machines measured one pass. The [Windows build](2026-12-30-windows-x64-rtx5060/method.md) predates the final MGD1 and PNG memory changes. The [M4 run](2026-12-30-macos-m4/method.md) changed the candidate rotation between batches. The two systems differ in processor, compiler and graphics API.

两端均为单轮测试。Windows 全量测试用的是最终内存优化之前的固定版本，M4 两批样本的候选轮换顺序有变化。硬件、编译器和图形接口也有差异，不能把整机时间差直接归因于显卡。
