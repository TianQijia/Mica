# Apple M4 · Mica 1.1.0

[Images and P95](images.csv) · [13 groups](groups.csv) · [Archive](archive.csv) · [Release source](https://github.com/TianQijia/Mica/tree/v1.1.0)

| Condition · 条件 | Value · 实测记录 |
|---|---|
| Hardware · 硬件 | Apple M4 (Mac16,10), 4 performance + 6 efficiency cores, 32 GiB |
| Build · 构建 | macOS 26.5.2 (25F84), macOS 26.2 SDK, Apple Clang 17.0.0, arm64, Python 3.13.3, Pillow 11.3.0 |
| Libraries · 依赖 | libjxl 0.13.0, WebP 1.6.0, libpng 1.6.53, libjpeg-turbo 3.1.4.1, Zstandard 1.5.7_1, zlib-ng 2.2.4, system zlib |
| Input · 输入 | 2,843 PNGs, 1,128,850,607 bytes, 1,278,278,638 pixels, 16 × 32 to 4,278 × 4,222 by area |
| Manifest · 清单 SHA-256 | `019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b` |
| Archive · 归档 | Five jobs, default Metal eligibility, 60 seconds of optional trials in Maximum, temporary files on the internal volume |
| Measurement · 测量 | One measured pass, no per-image warm-up. Archive and image timings ran sequentially. |

Run these commands from [the original benchmark checkout](https://github.com/TianQijia/Mica/tree/3ef279a) after the [build and checksum steps](../../docs/BENCHMARK.md). The benchmark worker uses the Studio 1.5 backend and its normal compiler flags. The archive command uses a local build of the tagged `shpack`. The test scripts and raw corpus are separate from the downloads.

在[原始基准版本](https://github.com/TianQijia/Mica/tree/3ef279a)中完成[构建和校验步骤](../../docs/BENCHMARK.md)后，运行以下命令。单图用 Studio 1.5 编解码实现和相同的编译参数，归档用正式版源码本地编译的 `shpack`。单轮计时，每张图不单独预热。两项测试串行执行。测试程序和数据集均未装进发行包。

~~~sh
run="$(mktemp -d "$PWD/build/benchmarks/run.XXXXXXXX")"
python3 -B scripts/benchmark-archive.py --all --jobs 5 --budget 60 --json "$run/archive.json"
python3 -B scripts/benchmark-images.py --all --csv "$run/images.csv" --json "$run/images.json"
echo "$run"
~~~

The historical Studio candidates are `vivid`, `hue`, `metalfit`, `turbo`, `archive`, `quick`, `quality`, `light` and `chroma`. The original experiment included additional candidates on the first 1,200 images. We retained just the requested rows, then measured the remaining 1,643 images with the shortlist. No time spent on the discarded modes or between batches is attributed to these rows. This changes the rotation of the modes, so treat small timing differences as provisional.

Studio 的九个候选档位为 `vivid`、`hue`、`metalfit`、`turbo`、`archive`、`quick`、`quality`、`light` 和 `chroma`。前 1,200 张也测了其他档位，汇总时仅保留指定方案的记录。后 1,643 张沿用这份精简名单。已剔除方案的耗时与两批之间的等待时间均未计入表格。两批测试的轮换顺序有变化，耗时接近时不宜推断稳定排名。

The `full` rows compare lossless outputs on the common set. The `opaque` rows restrict every mode to images with no transparency. P95 is the observation at rank `ceil(0.95 × N)` in ascending time order. A lossless row is on the frontier when no other tested lossless row in that subset matches or improves all three unrounded metrics and improves at least one. Studio 1.5’s menu retains the separate historical 34-illustration reference.

Archive's `kind_*` counts partition the files. The `codec_*` columns describe the inner pixels of those same entries when present. A plain or Zstandard entry can be the most efficient exact representation. In this run Maximum took 58.07 s more than Balanced to save another 17.43 MiB. The 60 s cap covers optional trials only. The modes also differ in their baseline choices, so their size ordering can change on other corpora.

`full` 表示全部共同合格的无损样本，`opaque` 表示各方案都仅取不透明图片。P95 取耗时从小到大第 `ceil(0.95 × N)` 项。若本组其他无损方案均无法在三项未取整的指标上同时不差于该方案且至少一项更好，则该方案位于前沿。Studio 1.5 菜单另标明采用历史 34 幅插画参考分。

归档明细中的 `kind_*` 按最终存储类型统计文件，`codec_*` 解释其中使用了哪种像素编码，不能与前者相加。原样存储或 Zstandard 也可能是保留原件最省空间的选择。本轮「极致优化」比「智能均衡」多用 58.07 秒，额外节省 17.43 MiB。60 秒预算仅限制额外试压。两档的基础选项也有差异，换一批图片后体积排序可能改变。

## What stayed as ordinary data · 哪些文件沿用普通存储

For diagnosis, we replayed Balanced on the same manifest and recorded the decisions in [PNG recognition](../../src/engine/archive/formats/png_recipe.cpp) and [payload selection](../../src/engine/archive/packing/blocks.cpp). The replay matched the timed run’s size of 917,059,183 bytes and all entry-kind and codec counts. Its diagnostic time is excluded. The 1,334 image and cross-image records and two duplicate references are outside the table.

为查明原因，另用相同清单复跑「智能均衡」，记录 [PNG 还原参数匹配](../../src/engine/archive/formats/png_recipe.cpp)和[存储方式选择](../../src/engine/archive/packing/blocks.cpp)的结果。复跑包为 917,059,183 字节，各存储类型和内部编码数量均与计时轮一致。诊断耗时未计入成绩。下表不含 1,334 条图像及跨图记录和 2 条重复引用。

| Reason · 原因 | Original PNG bytes · 输入字节 | Store · 原样 | Zstandard | Files · 张 |
|---|---:|---:|---:|---:|
| Indexed color · 调色板 | 38,617,279 | 986 | 64 | 1,050 |
| Grayscale · 灰度 | 378,422 | 6 | 6 | 12 |
| Interlaced RGB(A) · 交错图 | 3,018,225 | 7 | 1 | 8 |
| No exact DEFLATE match · 未能复现原压缩数据 | 499,972,523 | 240 | 148 | 388 |
| Larger image stream · 图像码流更大 | 6,122,839 | 17 | 14 | 31 |
| Recipe and index costs · 计入还原参数及索引后无收益 | 1,324,910 | 2 | 13 | 15 |
| Ordinary plan already competitive · 普通存储已不大于候选 | 1,614,644 | 0 | 3 | 3 |
| **Total · 合计** | **551,048,842** | **1,258** | **249** | **1,507** |

One additional indexed PNG was an exact duplicate. The 388 files without a DEFLATE match accounted for 44.29% of input bytes. Even retaining the original scanline filters, chunk sizes and metadata, Archive needs the same compressed stream to reproduce a PNG byte for byte. The ordinary storage path provides that guarantee.

还有一张调色板图与已有文件重复，已单独去重。388 张未能复现原压缩数据的图片占输入总字节数的 44.29%。即使已记录 PNG 每行的滤波方式、分块长度和元数据，仍需复现原来的压缩码流才能逐字节还原。无法匹配时，Archive 通过普通存储保留原件。

**Example · `photo_kodak/kodim03.png`**
The original 502,888-byte PNG uses the Sub filter on all 512 rows and a single IDAT chunk. Re-encoding the same 768 × 512 RGB samples with the default libpng writer used a different filter on 507 rows and produced 67 IDAT chunks, totaling 549,670 bytes for the entire file. Both decoded RGB buffers matched byte for byte. MGD1 stored the pixels in a 313,952-byte SHC. Balanced retained all 502,888 source bytes.

这张帽子照片的原 PNG 共 502,888 字节，512 行全部采用 Sub 滤波，图像数据集中在一个 IDAT 块里。把相同的 768 × 512 个 RGB 像素交给 libpng 默认编码器重写，507 行换了滤波方式，图像数据分成 67 个 IDAT 块，整份文件变为 549,670 字节。两份 PNG 解出的 RGB 逐字节相同。MGD1 用 313,952 字节的 SHC 保留画面，Archive 的智能均衡模式保留原来的 502,888 字节。
