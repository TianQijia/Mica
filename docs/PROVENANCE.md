# Mica · Code, models and references · 代码、模型与参考资料

This software is based in part on the work of the Independent JPEG Group.

Mica’s own code and documentation use the MIT License. For a binary distribution, see `LICENSE.txt`, `THIRD-PARTY.txt` and the accompanying library notices in the same folder as this file. The [source repository](https://github.com/TianQijia/Mica) includes a [library inventory](https://github.com/TianQijia/Mica/blob/main/THIRD-PARTY.md). Each third-party work retains its own terms.

Mica 自有代码和文档采用 MIT 许可证。使用发行包时，可在本文件同目录查看 `LICENSE.txt`、`THIRD-PARTY.txt` 和随附的库声明。[源码仓库](https://github.com/TianQijia/Mica)提供[依赖清单](https://github.com/TianQijia/Mica/blob/main/THIRD-PARTY.md)。第三方作品各自适用原有许可。

## Development history · 开发沿革

Mica grew out of an earlier illustration compression project. The initial import included `fitted.cpp`, `dict.cpp`, `pyramid.cpp`, `graph.cpp`, `learn.mm`, `jpeg_exact.cpp`, `tiles.cpp` and the stamp design in `assets/stamp.svg`. Mica 1.2.0 replaces the stamp with a single faceted cloud for Studio and three stacked clouds for Archive in `assets/mica-studio.svg` and `assets/mica-archive.svg`. OpenAI Codex assisted with implementation, tests and documentation. A review of the source, build scripts and available development notes found no identified source code imported from the research implementations listed below. Those records cannot establish the origin of every line or identify all influences on generated code.

Mica 源自早期插画压缩实验。最初导入的文件包括 `fitted.cpp`、`dict.cpp`、`pyramid.cpp`、`graph.cpp`、`learn.mm`、`jpeg_exact.cpp`、`tiles.cpp` 及印章图案 `assets/stamp.svg`，1.2.0 版以云母晶面的光泽为灵感，为 Studio 设计单朵云、为 Archive 设计三朵叠云，源图为 `assets/mica-studio.svg` 和 `assets/mica-archive.svg`。OpenAI Codex 参与了编程、测试和文档编写。核对源码、构建脚本和现存开发记录时，未找到从下列论文配套实现直接引入源码的记录。这些材料无法逐行证明代码出处，也无法追溯生成代码受过的全部影响。

## Model files · 模型文件

The files in `src/engine/image/models/` match the SHA-256 digests in the original training logs. Studio, `shc` and the native SHC decoder embed these parameters for the streams below. Changing a model can break decoding of existing files. MGD1 fits parameters separately for each image using Metal or Direct3D and writes them into the stream for integer CPU decoding.

`src/engine/image/models/` 下的文件与原训练日志中的 SHA-256 一致。Studio、`shc` 和原生 SHC 解码库内嵌这些参数，用于下表所列码流。更换模型可能导致旧文件无法解码。MGD1 另用 Metal 或 Direct3D 逐图拟合，将参数写入码流，由 CPU 以整数运算解码。

| File · 文件 | Stream · 码流 | SHA-256 |
|---|---|---|
| `extended.bin` | SHC1 (CXM) | `a0de00a1c7d2dc29b0dd95c80f5252116fcba9145554c258495ae207bd5da94b` |
| `pyramid.bin` | PYM1, PYF1 | `0bef423c6a2847a97f82063d195d51323c07cedb9b03fd1d89f150e25c363079` |

The original `train_context.py` initialized a 48 → 48 → 48 → 32 network for each model and exported quantized parameters and a lookup table. Both runs recorded PyTorch on MPS, seed 779, 25,000 steps and 14,858 bytes per file. Each used the same 54 images, including six local illustrations and the 48 external works credited below. The repository provides the resulting weights. The training scripts, private inputs and external images are outside this distribution, so a checkout alone cannot reproduce training.

原训练脚本 `train_context.py` 分别初始化两个 48 → 48 → 48 → 32 的网络，导出量化参数和查找表。两次训练均记录为 PyTorch MPS 后端，随机种子 779，训练 25,000 步，每份文件 14,858 字节。两次使用同一组 54 张图，包括 6 张本地插画与下表中的 48 张外部作品。仓库提供训练所得权重。发行内容不含训练脚本、私人素材及外部原图，因此仅凭仓库无法复现完整训练。

## External training artwork · 外部训练作品

The training inventory identifies [The Battle for Wesnoth](https://github.com/wesnoth/wesnoth/tree/8b1156967b98277fabdb059e33973c25d460e59e) as the source. Links point to the recorded revision. Artist and license labels follow the inventory and the project's [image metadata convention](https://wiki.wesnoth.org/ImageMetadata). The 29 [GPL-2.0-or-later](https://spdx.org/licenses/GPL-2.0-or-later.html) and 19 [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) entries describe the original artwork. This record makes no determination about how those terms apply to trained parameters. Mica grants no rights to the underlying artwork.

训练清单将外部来源记为《韦诺之战》，下表链接指向当时记录的版本。署名和许可按清单及该项目的[图片元数据约定](https://wiki.wesnoth.org/ImageMetadata)列出。29 幅标为 GPL-2.0-or-later，19 幅标为 CC BY-SA 4.0。这些标记描述原图。本记录未判定相关条款对训练参数的适用范围。Mica 不授予原图使用权。

| Source and files · 来源与文件 | Artist · 署名 | Count · 数量 | Recorded license · 记录许可 |
|---|---|---:|---|
| [Heir to the Throne](https://github.com/wesnoth/wesnoth/tree/8b1156967b98277fabdb059e33973c25d460e59e/data/campaigns/Heir_To_The_Throne/images/story) · `httt_story1`–`8` | Johann de Venecia (Johann) | 8 | GPL-2.0-or-later |
| [Liberty](https://github.com/wesnoth/wesnoth/tree/8b1156967b98277fabdb059e33973c25d460e59e/data/campaigns/Liberty/images/story) · `Halstead`, `frontier`, `island`, `return_to_Dallben_and_Delwyn` | blarumyrran | 4 | GPL-2.0-or-later |
| [The Rise of Wesnoth](https://github.com/wesnoth/wesnoth/tree/8b1156967b98277fabdb059e33973c25d460e59e/data/campaigns/The_Rise_Of_Wesnoth/images/story) · `trow_intro` 01, 03–10 and `trow_story` 01–04, 04a, 04b, 06, 13, 15 | Emilien Rotival (LordBob) | 18 | CC BY-SA 4.0 |
| [The South Guard](https://github.com/wesnoth/wesnoth/tree/8b1156967b98277fabdb059e33973c25d460e59e/data/campaigns/The_South_Guard/images/story) · `fall` | scavenger | 1 | CC BY-SA 4.0 |
| [Two Brothers](https://github.com/wesnoth/wesnoth/tree/8b1156967b98277fabdb059e33973c25d460e59e/data/campaigns/Two_Brothers/images/story) · `Two_Brothers_M1P2`, `Two_Brothers_M2P1` | Stefan | 2 | GPL-2.0-or-later |
| [Core](https://github.com/wesnoth/wesnoth/tree/8b1156967b98277fabdb059e33973c25d460e59e/data/core/images/story) · `grim-altar`, `landscape-coast`, `landscape-hills` 01–02, `landscape-mountains` 01–05, `swamp` 01–03 | Emilien Rotival (LordBob) | 12 | GPL-2.0-or-later |
| [Core](https://github.com/wesnoth/wesnoth/tree/8b1156967b98277fabdb059e33973c25d460e59e/data/core/images/story) · `landscape-battlefield`, `landscape-castle`, `landscape-plain` | Kathrin Polikeit (Kitty) | 3 | GPL-2.0-or-later |

## Second-generation GPU & CPU codecs (`GSC1` / `GSA1`) · 第二代编解码核心

Mica 2 uses original CUDA, Metal and portable C++ (`SPD2 CPU`) implementations for `GSC1` and byte-exact PNG/BMP/TIFF reconstruction. Its fitted coefficients come from sparse samples of the image being encoded and travel with that image, requiring no external neural weights. The two embedded legacy models above retain their role when an older SHC/SHPACK codec is read or encoded. [NVRTC](https://docs.nvidia.com/cuda/archive/12.9.1/nvrtc/index.html) compiles the CUDA device code at build time; runtime execution uses the installed NVIDIA driver or Apple Metal framework.

Mica 2 的 `GSC1` / `GSA1` 与 PNG/BMP/TIFF 原件重建使用项目自有的 CUDA、Metal 及可移植 C++（`SPD2 CPU`）实现。拟合参数仅来自当前图像的稀疏样本并随帧存储，无需外部模型权重；上方两份嵌入模型继续服务第一代兼容格式。设计调研包括 [DietGPU](https://github.com/facebookresearch/dietgpu) 的并行 rANS、[TurboWave](https://github.com/shrekoverflow/turbowave) 的局部可逆变换、[GDeflate](https://github.com/microsoft/DirectStorage/tree/main/GDeflate) 的并行码流，以及 [preflate-rs](https://github.com/microsoft/preflate-rs) 的原始压缩决策重建。这些项目不作为本程序的编解码依赖分发。

## Research references · 研究参考

Earlier design notes cited the following ideas. The module names identify where to inspect Mica’s approach. The papers’ benchmark results belong to their authors.

以下思路来自早期设计笔记列出的文献。模块名方便读者查看 Mica 的具体做法。论文中的实验成绩只代表原作者的实验。

| Publication · 文献 | Connection to Mica · 关联 |
|---|---|
| [Fitted Neural Lossless Image Compression](https://openaccess.thecvf.com/content/CVPR2025/papers/Zhang_Fitted_Neural_Lossless_Image_Compression_CVPR_2025_paper.pdf) (CVPR 2025) | Fitting at encode time. FIT1 uses per-image regression in `fitted.cpp`. 编码时拟合。FIT1 在 `fitted.cpp` 中按图做回归。 |
| [Lossless image compression method using vector quantization based on minimizing mean absolute error](https://doi.org/10.24425/bpasts.2025.154734) (2025) | Image-specific dictionaries. DIC1 maintains a color cache as pixels are reconstructed in `dict.cpp`. 逐图字典。DIC1 在 `dict.cpp` 中随像素重建更新颜色缓存。 |
| [Deep Lossy Plus Residual Coding for Lossless and Near-Lossless Image Compression](https://doi.org/10.1109/TPAMI.2023.3348486) (TPAMI 2024) | A base plus a residual. FUS1 can use a JPEG prediction and exact corrections in `fusion.cpp` and `common/jpeg_correction.hpp`. 基底加残差。FUS1 可使用 JPEG 预测和精确修正。 |
| [Practical Full Resolution Learned Lossless Image Compression](https://arxiv.org/abs/1811.12817) (L3C, CVPR 2019) and [Learned Lossless Image Compression with Interleaved Parallel Inference and Irregular Causal Reasoning](https://doi.org/10.1145/3770855.3817757) (KDD 2026) | Multiscale probability models and grouped inference, explored in `pyramid.cpp` and `parallel_pyramid.cpp`. 多尺度概率模型与分组推理，参见 PYM1、PYF1。 |
| [PerLIC](https://arxiv.org/abs/2611.37389) (preprint · 预印本) | Related reading on small integer CPU decoders. 小型整数 CPU 解码器的相关读物。 |

## JPEG XL and WebP in Mica 1.1.0 · JPEG XL 与 WebP 的来源

Early comparisons used JPEG XL alongside PNG and WebP. Mica 1.1.0 now ships [libjxl 0.13.0](https://github.com/libjxl/libjxl/tree/v0.13.0) and [libwebp](https://github.com/webmproject/libwebp). Studio 1.5 and Archive 1.4 use them to read static images and encode RGB pixels losslessly. SHC decoder 1.3 includes the corresponding decoders. Mica defines the `JXL1` and `WBP1` headers, checksums and codec selection. The upstream libraries produce and decode the embedded JPEG XL and WebP data. These modes use no Mica model weights.

早期基准将 JPEG XL 与 PNG、WebP 一同用于对照。Mica 1.1.0 已内置 libjxl 0.13.0 和 libwebp。Studio 1.5 和 Archive 1.4 用它们读取静态图片并无损编码 RGB 像素。SHC 解码库 1.3 内置相应解码器。Mica 定义 `JXL1`、`WBP1` 的头部、校验值和选优逻辑，内部 JPEG XL 和 WebP 数据由上游库编解码。这两种模式无需 Mica 的模型权重。

The [JPEG XL build script](https://github.com/TianQijia/Mica/blob/main/scripts/build-jxl.sh) records the exact source revisions and SHA-256 digests for libjxl, Highway, Brotli and skcms. The build collects their notices and the installed WebP version in `THIRD-PARTY.txt`. The [library inventory](https://github.com/TianQijia/Mica/blob/main/THIRD-PARTY.md) links to their upstream licenses. The CUDA project [cuJPEGXL](https://github.com/m-pilia/cujpegxl) appears in earlier reading notes only.

[JPEG XL 构建脚本](https://github.com/TianQijia/Mica/blob/main/scripts/build-jxl.sh)记录 libjxl、Highway、Brotli 和 skcms 的版本或提交及源码包 SHA-256。构建时会把这些项目的声明和实际使用的 WebP 版本写入 `THIRD-PARTY.txt`，各库上游许可链接见[依赖清单](https://github.com/TianQijia/Mica/blob/main/THIRD-PARTY.md)。CUDA 项目 cuJPEGXL 仅列在早期阅读笔记中。
