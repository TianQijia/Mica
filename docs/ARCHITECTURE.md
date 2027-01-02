# Mica architecture · Mica 架构

[Build · 构建](BUILD.md) · [Benchmarks · 基准测试](BENCHMARK.md) · [中文](#中文)

## English

**Mica 2 unifies byte-exact archiving (`GSA1`), single-image compression (`GSC1`), and in-memory desktop browsing.** Across Windows (`Mica Viewer.exe` + `mica.exe`), Apple silicon macOS (`Mica.app` + `mica`), and Linux x86-64 (`mica`), **SPD2 CPU**, **Metal**, and **CUDA** share the same `GSC1` and `GSA1` wire formats via [gsc_viewer.hpp](../src/engine/gpu/common/formats/gsc_viewer.hpp) and [gsa1.hpp](../src/engine/gpu/common/formats/gsa1.hpp). Default `.gsc` and `.gsa` operations preserve exact original file bytes and SHA-256 digests; `mica pack --pixels` provides an explicit pixel-only PNG mode.

**First-generation compatibility (`SHC` and `SHPACK1`).** Studio preserves decoded pixels; Archive preserves files. An SHC round trip produces a PNG with the same dimensions and straight RGBA8 samples, including RGB at zero alpha. It drops the source container, ICC profile and EXIF. An SHPACK round trip restores relative paths, empty directories, basic permissions and exact file bytes, including embedded metadata. Filesystem timestamps, extended attributes, ACLs and resource forks are outside this contract.

### Where to make changes

| Area | Entry points and responsibilities |
|---|---|
| Shared input | [convert.hpp](../src/engine/image/input/convert.hpp) and [convert.cpp](../src/engine/image/input/convert.cpp) define `imageExtensions()`, `canConvert()` and `imagePixels()`. An extension identifies a candidate. Decoding checks the actual image and preserves scanline order without applying EXIF rotation. |
| Image readers | The [input directory](../src/engine/image/input) separates PNG, JPEG, WebP, BMP, GIF and HEIF/AVIF into individual source files. [JPEG XL](../src/engine/image/codecs/jxl.cpp) shares a decoder with JXL1. The readers and archive engine exchange [byte buffers and RGB pictures](../src/engine/common/picture.hpp). |
| Resource limits | [image_limits.hpp](../src/engine/common/image_limits.hpp) separates structural `dimensions()` from the current allocation check `fits()`. Native bounds are 32,768 per side and 2²⁸ pixels total. The 512 MiB image input limit applies to image processing. Larger files can still take the ordinary archive path. |
| CLI | The [Windows launcher](../src/frontends/windows/cli/cli.cpp) and [macOS launchers](../src/frontends/macos/cli) pass UTF-8 arguments to [image_commands.cpp](../src/frontends/cli/image_commands.cpp) and [archive_commands.cpp](../src/frontends/cli/archive_commands.cpp). These shared frontends parse options, print help and select exit codes. |
| Studio | [app.mm](../src/frontends/macos/gui/studio/app.mm) and [gallery.inl](../src/frontends/macos/gui/studio/gallery.inl) implement the AppKit window and viewer. The GUI and CLI use [studio.hpp](../src/engine/image/services/studio.hpp) for preview, inspection, verification and conversion. In [core.cpp](../src/engine/image/services/core.cpp), `sh_run` adds checksums, wraps nonopaque images in [SRA1](../src/engine/image/services/sra.hpp) and compares decoded pixels before saving. The [benchmark](../scripts/benchmarks/image.mm) links the same [in-memory stream API](../src/engine/image/services/stream.hpp). |
| Native decoder | [shc.h](../src/decoder/shc.h) and [decode.cpp](../src/decoder/decode.cpp) expose a C ABI. `shc_info` inspects structure and the file checksum. Call `shc_decode_rgba` for full validation and straight RGBA8 in a separate caller-owned buffer. `shc_decode` returns RGB8. Discard output on error. |
| Archive | [gui.mm](../src/frontends/macos/gui/archive/gui.mm) and the [Windows UI](../src/frontends/windows/gui/archive.cpp) run the bundled `shpack`. [shpack.hpp](../src/engine/archive/container/shpack.hpp) exposes pack, optimize, verify and unpack. [shpack.cpp](../src/engine/archive/container/shpack.cpp) coordinates these operations and [file_io.hpp](../src/engine/common/file_io.hpp) publishes verified outputs. |
| Archive records | [Input scanning](../src/engine/archive/packing/input.cpp) feeds the [ordered writer](../src/engine/archive/packing/writer.cpp). [Image selection](../src/engine/archive/packing/images.cpp) and [block accounting](../src/engine/archive/packing/blocks.cpp) determine the stored payload. The [index](../src/engine/archive/container/index.cpp) validates references before the [reader](../src/engine/archive/container/reader.cpp) rebuilds files. |
| Archive listing | [visitDirectory](../src/engine/archive/container/catalog.hpp) visits entries in index order. [archive_output.cpp](../src/frontends/cli/archive_output.cpp) formats the current row as text, JSON for `shpack info` or TSV for the Windows list without copying the whole directory. |
| Reconstruction | [formats.cpp](../src/engine/archive/formats/formats.cpp) validates recipe framing and dispatches [PNG](../src/engine/archive/formats/png_recipe.cpp) and [WebP](../src/engine/archive/formats/webp_recipe.cpp). [BMP](../src/engine/image/input/bmp.cpp) preserves row padding and unused bytes. [JPEG](../src/engine/archive/formats/jpeg_exact.cpp) preserves coefficients. [Layers](../src/engine/archive/layers/layers.cpp) and [tiles](../src/engine/archive/layers/tiles.cpp) identify cross-image reuse. |

### Second-generation engine (`GSC1` / `GSA1`: CPU, Metal, and CUDA)

The unified `mica` CLI ([mica_commands.cpp](../src/frontends/cli/mica_commands.cpp)), the desktop viewers ([macOS AppKit](../src/frontends/macos/gui/mica/) and [Windows Win32](../src/frontends/windows/viewer/)), and the compatibility CLIs ([gsc_commands.cpp](../src/frontends/cli/gsc_commands.cpp) and [gsa_commands.cpp](../src/frontends/cli/gsa_commands.cpp)) all share one format layer in [gpu/common/formats](../src/engine/gpu/common/formats/) paired with the portable host codec in [cpu/gsc](../src/engine/cpu/gsc/). `GSC1` is the pixel and byte codec (with `SRC1`, `BMP1`, `TIF1`, and `IMG1` source envelopes). `GSA1` adds paths, file metadata, batch offsets, CPU `Zstd`/`STORE` ordinary blocks, and SHA-256 digests. `GPB1` and `MPR1` are internal PNG replay records. A preset (`Standard` vs `--fast`) changes encoder decisions only; the frame header tells any backend how to reconstruct the exact data.

The [frame layout](../src/engine/gpu/common/runtime/frame_layout.cuh) is compiled by the host and the device. Both backends share the [image predictors](../src/engine/gpu/common/image/), [byte-frame rules](../src/engine/gpu/common/entropy/) and [PNG forecast and replay](../src/engine/gpu/common/png/). The [Metal build](../scripts/macos/gsc-metal.sh) embeds MSL for the system compiler. The [CUDA build](../src/engine/gpu/cuda/cuda.cmake) embeds native modules and PTX. The [reference readers and round trips](../tests/cuda/) check CPU-authored and GPU-authored frames independently of the older SHC decoder.

### Platform boundaries

The [Windows build](../CMakeLists.txt) links the same C++ codec, container, sampling, prediction, recipe and verification sources as macOS. AppKit and [Win32](../src/frontends/windows/gui) provide the two user interfaces. The Windows Studio preview calls `sh_preview` and the applications run the adjacent CLIs for long jobs. Only system image fallback uses [ImageIO](../src/engine/platform/macos/imageio.mm) or [WIC](../src/engine/platform/windows/wic.cpp). [Windows file I/O](../src/engine/platform/windows/archive_io.hpp) handles wide paths, reparse points and read-only attributes. [archive_hash.hpp](../src/engine/archive/container/archive_hash.hpp) selects CommonCrypto or BCrypt SHA-256.

Metal and [Direct3D 11](../src/engine/gpu/d3d11/gpu_windows.cpp) implement the same integer network, per-image fitting, delta and Zstandard interfaces. Both use the [model layout](../src/engine/gpu/common/gpu_model.hpp), [training plan](../src/engine/gpu/common/learn_plan.hpp), [match finder](../src/engine/gpu/common/gpu_zstd_match.inc) and [Zstandard sequence selection and validation](../src/engine/gpu/common/gpu_zstd.cpp). The native kernels use different buffer layouts and synchronization primitives. Training can produce different weights across devices. All decoders use the quantized weights stored in the stream. No adapter ID or shader is part of the file format.

### Still-image input and SHC streams

The [shared HEIF reader](../src/engine/image/input/heif.cpp) identifies the primary image and its auxiliary references in HEIC, HEIF and AVIF. For a single straight alpha plane, Windows requests `GUID_WICPixelFormat8bppAlpha` through `IWICBitmapSourceTransform` and writes those bytes into the RGBA buffer. Some decoders report ordinary BGR even when an alpha plane exists. Missing alpha, premultiplication and unsupported auxiliary images stop conversion. Archive can still store the original bytes.

Studio 1.6 and Archive 1.6 accept single-frame WebP and JPEG XL. WebP input can be lossy or lossless. [JPEG XL input](../src/engine/image/codecs/jxl.cpp) can be a bare codestream or a container. The decoder keeps the stored orientation and accepts up to 8 bits per sample, with an optional straight alpha channel. Studio rejects animations, floating-point or higher-depth samples, premultiplied JPEG XL alpha and extra channels other than alpha. Archive can preserve such files as ordinary bytes.

The **input format** and **SHC pixel codec** are separate choices. For example, `shc pack jxl photo.webp photo.shc` encodes the decoded RGB samples of a WebP file with lossless JPEG XL. The output is an SHC file. The C decoder accepts complete SHC files, including those with these new inner streams.

| Studio mode or Archive `--codec` | SHC tag | Header word at offset 4 | RGB payload starting at offset 16 |
|---|---|---|---|
| `jxl1`, `jxl` (alias `jxl3`), `jxl7` | `JXL1` | Effort 1, 3 or 7 respectively | [Lossless JPEG XL](../src/engine/image/codecs/jxl.cpp), RGB8, identity orientation |
| `webp` | `WBP1` | Zero, reserved | [Lossless WebP](../src/engine/image/codecs/webp.cpp), RIFF with VP8L, preset z4, up to 16,383 pixels per side |

Each 16-byte header has a four-byte tag followed by three little-endian 32-bit words for the codec setting, width and height. Two more little-endian words follow the payload. The first is the CRC32 of the decoded RGB bytes. The second is the CRC32 of everything preceding it, including the first checksum. For nonopaque images, Studio puts the complete RGB stream inside `SRA1`, with a separately compressed alpha plane and checksums for the plane and envelope. The decoder checks the envelope once and reuses the validated ranges.

**Reader compatibility.** `JXL1` and `WBP1` require Studio 1.5 or SHC decoder 1.3 for `.shc` files, and Archive 1.4 for `.shpack` entries. New readers retain the earlier stream tags and archive kind numbers. Native decoder 1.3 keeps the three C entry points unchanged and includes its codec dependencies. An older reader can encounter an unknown inner codec even when the outer tag is still `SRA1` or `SHPACK1`. To share a single image with older Studio versions, select a compatible codec such as `fusion`.

Each [pixel codec](../src/engine/image/codecs) owns its stream entry points. The [shared headers](../src/engine/image/codecs/common) hold the range coder, regressions and band layouts. [PYM1](../src/engine/image/codecs/pyramid.cpp) and [PYF1](../src/engine/image/codecs/parallel_pyramid.cpp) use the same loaded pyramid model. [CXM](../src/engine/image/codecs/context.cpp) has separate weights. FIT1 and its dictionary variants delegate palette and sparse-image fallbacks to [TUR1](../src/engine/image/codecs/turbo.cpp).

### Automatic and manual selection

Studio and Archive on both platforms share [menu identifiers and display order](../src/engine/image/services/modes.hpp) and the [QOI scoring formula](../scripts/benchmarks/menu_scores.py). The [generated tables](../src/engine/image/services/scores.hpp) hold separate [Windows](../benchmark/2026-12-30-windows-x64-rtx5060/menu.md) and [M4](../benchmark/2026-12-30-macos-m4/menu.md) results. The 32-bit and 64-bit Windows applications use the same Windows x64 table. Each platform has its own full and sample baselines. The reference scores do not determine the choice on the current machine.

[choice.hpp](../src/engine/image/services/choice.hpp) samples up to 65,536 RGB pixels. It uses the whole image when it fits and otherwise takes four regions without rescaling. Each candidate must decode back to the sample. In Studio, if the smallest verified stream has `n` bytes, the fastest encoder among candidates up to `n + floor(n/50)` bytes wins. This 2% rule applies to the **sample**. Timing can change the choice between runs, and full-image sizes can rank differently.

| Operation | How the codec is chosen |
|---|---|
| Studio `auto` (default) | Tests FUS1, TUR1, SPD1, JPEG XL e1 and e3, plus WebP z4 when the original dimensions fit. Reuses the winning stream for a whole-image sample. A failed full-size encode can fall back to FUS1. |
| Archive balanced, `--codec auto` (default) | Try SPD1, FUS1, DIC1, HUE1, VIV1 and TUR1. Skip HUE1 and VIV1 below 65,536 pixels or without GPU training. Choose the shortest verified encode plus decode time. Break exact ties in trial order. Reuse the result by recipe family, size class and GPU eligibility. |
| Archive `--max` with automatic selection | Starts with the dual FUS1 / QCH1 Fine policy and tries additional full-image encodings, including JPEG XL e7, as the time budget allows. Keeps the smallest verified stream tried. |
| Manual selection | Both tools use the same keys. Run `shpack --codecs` for all 26 options. Archive can reuse existing data or choose ordinary storage. `--fast` skips pixel selection. |

### Reading the archive path

The [five-row window](../src/engine/image/codecs/common/sample_window.hpp) holds the vertical neighborhood of each predictor within a strip. FIT1 and DIC1 keep two rows of residuals. SPD1, MGD1, VIV1 and HUE1 retain the previous channel’s residuals at each position. The [shared sampler](../src/engine/image/codecs/common/trained_bands.hpp) keeps the order of training examples in each GPU context. A [fixed-fitter test](../tests/gpu/test_mgd.cpp) checks the exact input and stream fingerprints for all three GPU-trained modes. The [CPU regression](../tests/integration/test_shc.py) checks complete FIT1, DIC1 and SPD1 streams. Both Metal and Direct3D run [the same test](../tests/gpu/fit_regression.hpp) on 24 column orders and three pass counts.

Archive accounts for cached parents and work in flight when choosing image dependencies. For an eligible PNG the ordinary packer can reuse the validated RGBA input, check each reconstructed filter row against the inflated source and compare the full original byte stream. [Progress events](../src/engine/archive/container/progress.hpp) report actual work per file, including candidate checks and replayed PNG output. The time shown in each app is independent of the estimated overall percentage.

With `--jobs N`, independent image leaves and ordinary files can be fully decoded, checked and written in bounded workers. The reader locks only the archive seek/read operation; block hashes and decompression run outside that lock. The main thread owns the dependency cache, and a shared parent is reconstructed there before its consumers. Pack uses a reusable bounded preparation pool with a queue deeper than the worker count, subject to the byte budget. One owner receives results and keeps the index and deduplication commits ordered; explicit independent CPU modes (`--independent --codec MODE`) can encode and check pixels in the read-ahead tasks, prepare full IMG1 repair frames, hash candidate blocks and release decoded canvases before ordered commit. Non-maximum CPU pack also prepares original-file hashes and ordinary Zstd candidate blocks in read-ahead; dedup-aware cost accounting still happens at commit. An ordinary large file streams independent 2 MiB Zstd blocks through a bounded queue, even if it is the only file in the archive. The final on-disk block check is also parallel. Workers share a memory reservation budget, and publication still waits for every check to finish. For independent CPU Balanced archives, the owner calibrates the first image of each class; subsequent read-ahead tasks reuse only its established winner and exact Fusion fallback. Independent archives do not retain a decoded-picture FIFO. Ordinary large files also inflate and check blocks in parallel, with whole-file SHA-256 and output ordered. Explicit second-pass `shpack optimize --cross-image IN OUT` can add profitable layer/tile references to an independently encoded archive, keeping its existing SHC streams as baselines. It writes a separate archive, verifies the original manifest and bytes, and retains the input bytes if the output is not smaller. Existing one-pass adaptive/cross-image choices and newly introduced cross-picture dependencies still have ordered portions; no bitstream changes.

SHPACK1 stores blocks of up to 2 MiB and a compressed index near the end. Ordinary files can use raw or Zstandard blocks. Identical files can share an earlier entry. Layer, tile and JPEG grid references also point to earlier entries, keeping dependencies acyclic. A nested `.shpack` is restored as a file. Extract each level separately.

Archive 1.6 keeps SHPACK1 record IDs 0–12 and appends 13–25 for additional pixel streams. The new streams require Archive 1.6 even if embedded in the original IMG1 record type. An older reader may list such an archive without being able to verify or extract it. To prepare a package for an older reader, run `shpack pack --fast` on the originals. Optimizing an archive can preserve an existing stream. Presets sharing a bitstream share its reader. Dual selection writes the winning tag. Neural streams can be decoded on the CPU. A file recipe can reconstruct the original container from an RGB stream and additional data. `IMG1` bundles a pixel stream, optional alpha and repair data. Archive compares storage costs including recipes, shared blocks and references. It can keep the original bytes or use Zstandard even when a pixel codec was selected. For example, balanced mode ordinarily stores incoming WebP files directly to avoid replaying their original encoder on extraction. `--force-shc` can increase size. `--fast` skips ordinary image transcoding. Use `shpack info` to inspect the stored kind, codec and JPEG XL effort when available.

New packs skip Finder `.DS_Store` files at every depth. Optimization keeps all old entries. It checks paths, modes, sizes, file types and SHA-256, verifies reconstruction and publishes to a new path. If the candidate fails to shrink the complete archive, the output is a copy of the original.

### Extension checklist

1. **Input format** — Update shared recognition and decoding, both apps' GUI and CLI paths, help and [parity tests](../tests/integration/test_parity.py). Check both `--formats` outputs. Test alpha, hidden RGB and unsupported variants. Studio must explain a rejection. Archive must retain the original bytes when transcoding is unavailable. Never re-encode JPEG lossily.
2. **Pixel codec** — Keep existing mode numbers and stream signatures stable. Give incompatible streams a new signature. Update Studio dispatch, the menu and [scores](../src/engine/image/services/scores.hpp), CLI help, [decoder sources](../src/decoder/sources.sh), decoder dispatch and relevant builds. For archive use, also update its codec selection, reader and `--codecs`. Test previous releases' files with the new CLI and C decoder.
3. **Archive record** — Preserve existing `Kind` values. Update index serialization, validation, extraction, inspection, GUI labels and optimization together. Version incompatible changes and document the minimum reader. Test older archives, individual extraction with dependencies, nested packs, malformed inputs and no-gain optimization.
4. **Limits and acceleration** — Keep listing independent of available RAM. Compare `--limits` on both tools, allowing for live budget changes. Exercise low-memory fallback and 16K with `make test-large`. Validate a CPU decode of streams trained with Metal or Direct3D. See the [benchmark protocol](BENCHMARK.md) for measurement.

## 中文

**Mica 2 将逐字节归档（`GSA1`）、单图压缩（`GSC1`）与内存级桌面查看器整合为统一架构。** Windows（`Mica Viewer.exe` + `mica.exe`）、Apple 芯片 macOS（`Mica.app` + `mica`）与 Linux x86-64（`mica`）通过 [gsc_viewer.hpp](../src/engine/gpu/common/formats/gsc_viewer.hpp) 和 [gsa1.hpp](../src/engine/gpu/common/formats/gsa1.hpp) 共用同一套 `GSC1` / `GSA1` 格式层，支持 **SPD2 CPU**、**Metal** 与 **CUDA** 三后端跨平台互读。`.gsc` 与 `.gsa` 默认均逐字节保留原文件并校验 SHA-256；`mica pack --pixels` 为显式的 PNG 像素无损模式。

**第一代兼容体系（`SHC` 与 `SHPACK1`）：Studio 保留解码后的像素，Archive 保留原文件。** SHC 解码输出 PNG，尺寸与非预乘 RGBA8 数据逐像素一致，包括透明度为零处的 RGB。原容器、ICC 和 EXIF 会丢失。SHPACK 解包恢复相对路径、空目录、基本权限和完整文件字节，包括文件内元数据。文件系统时间戳、扩展属性、ACL 与资源分支不在保证范围内。

### 修改入口

| 模块 | 入口与职责 |
|---|---|
| 共用输入 | [convert.hpp](../src/engine/image/input/convert.hpp) 和 [convert.cpp](../src/engine/image/input/convert.cpp) 提供 `imageExtensions()`、`canConvert()` 和 `imagePixels()`。先按扩展名筛选，再按实际图片检查。解码保持扫描行顺序，不应用 EXIF 旋转。 |
| 图片读取 | [输入目录](../src/engine/image/input)中 PNG、JPEG、WebP、BMP、GIF 和 HEIF/AVIF 分别有独立源文件。[JPEG XL](../src/engine/image/codecs/jxl.cpp) 与 JXL1 共用解码器。读取器和归档后端共用[字节缓冲与 RGB 图像类型](../src/engine/common/picture.hpp)。 |
| 资源限制 | [image_limits.hpp](../src/engine/common/image_limits.hpp) 用 `dimensions()` 检查结构，用 `fits()` 判断当前内存是否足够。原生端单边上限 32,768，总像素上限 2²⁸。图片处理的输入上限为 512 MiB，更大的文件仍可作为普通数据归档。 |
| 命令行 | [Windows 入口](../src/frontends/windows/cli/cli.cpp)和 [macOS 入口](../src/frontends/macos/cli)把 UTF-8 参数传给 [image_commands.cpp](../src/frontends/cli/image_commands.cpp) 和 [archive_commands.cpp](../src/frontends/cli/archive_commands.cpp)。这两个共用前端负责解析参数、显示帮助和设置退出码。 |
| Studio | [app.mm](../src/frontends/macos/gui/studio/app.mm) 和 [gallery.inl](../src/frontends/macos/gui/studio/gallery.inl) 负责 AppKit 窗口及查看器。界面和命令行通过 [studio.hpp](../src/engine/image/services/studio.hpp) 调用预览、检查、校验与转换功能。[core.cpp](../src/engine/image/services/core.cpp) 中的 `sh_run` 写入校验值，对含透明度的图像增加 [SRA1](../src/engine/image/services/sra.hpp) 封装，回读并核对像素后才保存。[基准程序](../scripts/benchmarks/image.mm)链接同一套[内存码流接口](../src/engine/image/services/stream.hpp)。 |
| 原生解码库 | [shc.h](../src/decoder/shc.h) 和 [decode.cpp](../src/decoder/decode.cpp) 提供 C 接口。`shc_info` 检查结构和文件校验值。完整校验可调用 `shc_decode_rgba`，由调用者提供独立缓冲区接收非预乘 RGBA8。`shc_decode` 输出 RGB8。出错时丢弃结果。 |
| Archive | [gui.mm](../src/frontends/macos/gui/archive/gui.mm) 和 [Windows 窗口](../src/frontends/windows/gui/archive.cpp) 调用随附的 `shpack`。[shpack.hpp](../src/engine/archive/container/shpack.hpp) 提供打包、优化、校验和解包接口。[shpack.cpp](../src/engine/archive/container/shpack.cpp) 负责调度，[file_io.hpp](../src/engine/common/file_io.hpp) 负责发布经校验的输出。 |
| 归档记录 | [扫描器](../src/engine/archive/packing/input.cpp)准备输入，[写入器](../src/engine/archive/packing/writer.cpp)按序提交。[图像择优](../src/engine/archive/packing/images.cpp)与[数据块成本计算](../src/engine/archive/packing/blocks.cpp)共同决定保存方式。[索引](../src/engine/archive/container/index.cpp)先校验引用关系，[读取器](../src/engine/archive/container/reader.cpp)再重建文件。 |
| 归档列表 | [visitDirectory](../src/engine/archive/container/catalog.hpp) 按索引顺序提供条目。[archive_output.cpp](../src/frontends/cli/archive_output.cpp) 逐行输出文本、`shpack info` 所需的 JSON 或 Windows 列表所需的 TSV，无需复制整个目录。 |
| 原文件重建 | [formats.cpp](../src/engine/archive/formats/formats.cpp) 校验配方头并分派给 [PNG](../src/engine/archive/formats/png_recipe.cpp) 和 [WebP](../src/engine/archive/formats/webp_recipe.cpp) 重建模块。[BMP](../src/engine/image/input/bmp.cpp) 保留行尾填充和未使用字节，[JPEG](../src/engine/archive/formats/jpeg_exact.cpp) 保留系数。[图层](../src/engine/archive/layers/layers.cpp)和[像素块](../src/engine/archive/layers/tiles.cpp)负责跨图复用。 |

### 第二代统一引擎（`GSC1` / `GSA1`：CPU、Metal 与 CUDA）

统一命令行 `mica`（[mica_commands.cpp](../src/frontends/cli/mica_commands.cpp)）、桌面查看器（[macOS AppKit](../src/frontends/macos/gui/mica/) 与 [Windows Win32](../src/frontends/windows/viewer/)）以及兼容命令行入口（[gsc_commands.cpp](../src/frontends/cli/gsc_commands.cpp) 和 [gsa_commands.cpp](../src/frontends/cli/gsa_commands.cpp)）共用 [gpu/common/formats](../src/engine/gpu/common/formats/) 格式层与 [cpu/gsc](../src/engine/cpu/gsc/) 可移植 CPU 编解码器。`GSC1` 负责像素帧、字节帧及单图原件封装（`SRC1`、`BMP1`、`TIF1`、`IMG1`）；`GSA1` 在此基础上提供目录索引、批次偏移、普通文件 `CPU-ZSTD`/`CPU-STORE` 分块和独立 SHA-256 校验。`GPB1` 与 `MPR1` 为内部 PNG 原件重建记录。标准档与 `--fast` 快速档仅改变编码端选优策略，解码端按帧头自动识别并还原。

主机和设备共同编译[帧布局常量](../src/engine/gpu/common/runtime/frame_layout.cuh)，两端共用[图像预测](../src/engine/gpu/common/image/)、[字节帧规则](../src/engine/gpu/common/entropy/)和 [PNG 匹配及回放](../src/engine/gpu/common/png/)。[Metal 构建](../scripts/macos/gsc-metal.sh)内嵌 MSL，由系统编译。[CUDA 构建](../src/engine/gpu/cuda/cuda.cmake)内嵌原生模块与 PTX。[独立参考解码与回归](../tests/cuda/)用于交叉检验 CPU 构造帧和 GPU 生成帧。[真机样本](../tests/cuda/INTEROP.md)还覆盖两个平台间的双向互读。

### 平台边界

[Windows 构建](../CMakeLists.txt) 与 macOS 共用 C++ 编解码、封装、试压选优、预测、原文件重建和校验代码。AppKit 和 [Win32](../src/frontends/windows/gui) 分别提供界面。Windows Studio 直接调用 `sh_preview` 预览，耗时任务交给同目录的命令行程序。只有系统图片解码需要 [ImageIO](../src/engine/platform/macos/imageio.mm) 或 [WIC](../src/engine/platform/windows/wic.cpp)。[Windows 文件接口](../src/engine/platform/windows/archive_io.hpp) 处理宽字符路径、重解析点和只读属性。[archive_hash.hpp](../src/engine/archive/container/archive_hash.hpp) 封装 CommonCrypto 与 BCrypt 的 SHA-256 接口。

Metal 与 [Direct3D 11](../src/engine/gpu/d3d11/gpu_windows.cpp) 对接同一组整数网络、逐图拟合、差值和 Zstandard 接口。两端共用[模型布局](../src/engine/gpu/common/gpu_model.hpp)、[训练任务划分](../src/engine/gpu/common/learn_plan.hpp)、[匹配搜索](../src/engine/gpu/common/gpu_zstd_match.inc)、[Zstandard 序列选择与回读校验](../src/engine/gpu/common/gpu_zstd.cpp)。设备端的缓冲区访问和线程同步按平台实现。训练结果可能随设备变化，解码使用码流里的量化权重，格式中不包含显卡型号和着色器。

### 静态图输入与 SHC 码流

[共用的 HEIF 读取器](../src/engine/image/input/heif.cpp)识别 HEIC、HEIF、AVIF 的主图和辅助图引用。部分 Windows 解码器会把带透明度的图片报告为普通 BGR。遇到独立的非预乘透明平面时，程序通过 `IWICBitmapSourceTransform` 请求 `GUID_WICPixelFormat8bppAlpha`，把返回的字节逐像素写回 RGBA 缓冲区。取不到透明度、使用预乘透明度或带有不支持的辅助图时，程序会终止图像转换。Archive 仍可完整保存原件。

Studio 1.6 和 Archive 1.6 均支持单帧 WebP 和 JPEG XL。WebP 输入可为有损或无损文件。[JPEG XL 输入](../src/engine/image/codecs/jxl.cpp)支持裸码流及容器，按存储方向读取，每个样本最多 8 位，可带非预乘透明通道。对于动画、浮点或更高位深样本，以及使用预乘透明度或带其他附加通道的 JPEG XL，Studio 会拒绝转换，Archive 可按普通文件保存原始字节。

**输入格式**和 **SHC 像素编码**可以分别选择。例如，`shc pack jxl photo.webp photo.shc` 先读取 WebP 的 RGB 像素，再用无损 JPEG XL 编码，最终生成 SHC 文件。C 解码库接收完整的 SHC 文件，支持以下两种新增的内部码流。

| Studio 模式或 Archive 的 `--codec` 参数 | SHC 标识 | 偏移 4 的参数 | 从偏移 16 开始的 RGB 数据 |
|---|---|---|---|
| `jxl1`、`jxl`（别名 `jxl3`）、`jxl7` | `JXL1` | 编码档位依次为 1、3、7 | [无损 JPEG XL](../src/engine/image/codecs/jxl.cpp)，RGB8，方向为正向 |
| `webp` | `WBP1` | 保留字段，值为 0 | [无损 WebP](../src/engine/image/codecs/webp.cpp)，RIFF 容器中的 VP8L，预设 z4，单边最多 16,383 像素 |

两种码流的头部均为 16 字节。前 4 字节是标识，随后三个小端 32 位整数依次表示编码参数、宽度和高度。像素码流末尾另有两个小端 32 位整数，依次为解码后 RGB 字节的 CRC32 和此前全部字节的 CRC32，后者包含前一个校验值。只要有一个像素的 Alpha 值小于 255，Studio 就将完整 RGB 码流放入 `SRA1`，另存压缩后的透明通道、透明通道校验值和外层校验值。解码时只校验一次外层，再复用已验证的数据范围。

**读取兼容性。** 使用 `JXL1` 或 `WBP1` 的 `.shc` 需要 Studio 1.5 或 SHC 解码库 1.3，使用这些编码的 `.shpack` 条目需要 Archive 1.4。新版保留旧码流标识和归档类型编号。原生解码库 1.3 内置编解码依赖，三个 C 函数接口不变。旧版即使能识别 `SRA1` 或 `SHPACK1` 外层标识，也可能无法读取新的内部编码。给旧版 Studio 用户发送单张图片时，可手动选择 `fusion` 等兼容模式。

每个[像素编码器](../src/engine/image/codecs)有独立的码流入口。[公共头文件](../src/engine/image/codecs/common)提供区间编码、回归和条带布局。[PYM1](../src/engine/image/codecs/pyramid.cpp) 和 [PYF1](../src/engine/image/codecs/parallel_pyramid.cpp) 共用加载后的金字塔模型，[CXM](../src/engine/image/codecs/context.cpp) 独立加载权重。FIT1 及其字典变体按需调用 [TUR1](../src/engine/image/codecs/turbo.cpp) 处理调色板或稀疏图像。

### 自动与手动选择

两端 Studio 和 Archive 共用[选项编号与顺序](../src/engine/image/services/modes.hpp)以及[评分公式](../scripts/benchmarks/menu_scores.py)。[生成的分数表](../src/engine/image/services/scores.hpp)按系统选择 [Windows](../benchmark/2026-12-30-windows-x64-rtx5060/menu.md) 或 [M4](../benchmark/2026-12-30-macos-m4/menu.md) 数据。Windows x86、x64 共用 Windows x64 数据。两端各自从全量和抽样数据计算 FUS1 基准。自动选优按本机实测决定，不查参考分。

[choice.hpp](../src/engine/image/services/choice.hpp) 最多取 65,536 个 RGB 像素试压。小图使用整图，大图从四个区域取样，保持原始分辨率。候选码流须先回读并核对样本。在 Studio 中，若通过验证的最小码流为 `n` 字节，则在不超过 `n + floor(n/50)` 字节的候选中选择编码最快的方案。2% 规则针对**试压样本**。计时变化可能影响选择，整图体积排序也可能与样本不同。

| 操作 | 选择方式 |
|---|---|
| Studio 默认 `auto` | 比较 FUS1、TUR1、SPD1、JPEG XL e1 和 e3。原图尺寸允许时也比较 WebP z4。整图参与试压时直接复用胜出的码流。局部试压后，若整图编码失败，可回退到 FUS1。 |
| Archive 默认智能均衡，`--codec auto` | 依次试压 SPD1、FUS1、DIC1、HUE1、VIV1、TUR1。小于 65,536 像素或无法使用 GPU 训练时跳过 HUE1、VIV1。选回读一致且编码加解码耗时最短的一项，耗时相同保留先试项。同一任务内按还原配方、尺寸和训练条件复用选择。 |
| Archive 自动选择搭配 `--max` | 先用双路选优比较 FUS1 和 QCH1 精细，在时间预算内继续尝试其他整图编码，包括 JPEG XL e7。保留已试方案中通过校验且体积最小的码流。 |
| 手动选择 | 两个工具使用相同的命令名称。运行 `shpack --codecs` 查看全部 26 项。仍可复用已有数据或采用普通存储。`--fast` 禁用手动像素编码。 |

### 归档流程

各预测器用[共用五行缓存](../src/engine/image/codecs/common/sample_window.hpp)保存每个条带内纵向预测所需的邻域。FIT1、DIC1 只保留两行残差。SPD1、MGD1、VIV1、HUE1 保留上一通道各位置的残差。[共用取样代码](../src/engine/image/codecs/common/trained_bands.hpp)保持各组训练数据的顺序。[固定拟合器测试](../tests/gpu/test_mgd.cpp)核对三个 GPU 训练档的采样与码流，[CPU 回归测试](../tests/integration/test_shc.py)核对 FIT1、DIC1、SPD1 的完整码流。Metal 和 Direct3D 用[同一组测试](../tests/gpu/fit_regression.hpp)验证 24 种特征列顺序和三种训练轮数。

Archive 在选择跨图依赖时将缓存父图和并发预读计入预算。常规打包可以复用已校验的 PNG 像素，将重建的每一行滤波数据与原图解压后的内容比对，再核对完整原始文件。[进度事件](../src/engine/archive/container/progress.hpp)按文件记录实际处理阶段，包括候选编码试压、回读与 PNG 压缩流核对。界面上的已用时间独立于整包百分比。

`--jobs N` 可让独立叶节点图片和普通文件在受限工作线程中完成解码、校验与写入。读取锁只保护归档定位和读取，块摘要及解压在锁外并行运行。依赖缓存仍由主线程管理。打包使用可复用的有界预处理工作池，队列窗口可超过工作线程数但仍受字节预算约束；一个协调线程收集结果，负责索引与去重的有序提交；显式独立 CPU 模式（`--independent --codec MODE`）可在预读任务中编码并回读验证像素、生成完整 IMG1 修正帧、计算候选块摘要，提交前释放解码画布；非极致 CPU 打包也会在预读时计算原文件摘要及普通 Zstd 备选块，提交时仍重新按去重状态核算成本。单个普通大文件也可通过有界队列并行压缩独立的 2 MiB Zstd 数据块。包尾落盘数据块核验也可并行。工作线程共用内存预算，所有校验完成后才发布结果。独立 CPU 智能均衡模式按类别由主线程首次校准，后续预读任务复用已确定的胜出编码及相同的 Fusion 回退规则；独立归档不再保留已解码图片 FIFO。普通大文件也可并行解压与核验各块，整文件 SHA-256 及输出保持字节顺序。先独立打包后，可显式使用 `shpack optimize --cross-image IN OUT`，以已有 SHC 码流为基线，另存可获益的图层/字典依赖。二次优化完整检查文件清单和原字节；整包不更小则保持原包字节。原有一遍式自适应/跨图选择及新引入的依赖仍存在有序阶段，不修改码流格式。

SHPACK1 将数据分为最大 2 MiB 的块，在包尾附近保存压缩索引。普通文件可按块原样保存或用 Zstandard 压缩。重复文件可引用先前条目。图层、像素块和 JPEG 九宫格也只引用更早的条目，防止循环依赖。嵌套的 `.shpack` 会还原为文件，需要逐层解包。

Archive 1.6 保留 SHPACK1 记录编号 0–12，新增编号 13–25 用于扩展像素码流。新增码流即使封装在已有的 IMG1 记录中，也需要 Archive 1.6。旧版有时能列出目录，却无法校验或解压。要兼容旧版，请用 `shpack pack --fast` 从原件重新打包，优化已有归档可能保留新版码流。共用码流的档位使用同一读取器，双路选优写入实际胜出的标识，神经网络码流可用 CPU 解码。文件还原配方可通过 RGB 码流和附加数据重建原始容器。`IMG1` 记录包含像素码流、可选的透明度和修正数据。归档器计入配方、共享块和引用开销后再与普通存储比较。即使已指定像素编码，也可能保留原文件字节或用 Zstandard 压缩。例如，智能均衡模式通常将输入的 WebP 按普通文件保存，避免解压时重新运行原编码器。`--force-shc` 可能增大体积。`--fast` 跳过普通图片重编码。`shpack info` 可查看实际存储类型、编码和可读取的 JPEG XL 档位。

新建归档时会跳过各层的 `.DS_Store` 文件。优化会保留旧包全部条目，核对路径、权限、大小、类型和 SHA-256，验证可还原后另存到新路径。若候选包的完整文件长度没有变小，则另存原包副本。

### 扩展检查清单

1. **输入格式** — 同步更新共用识别与读取逻辑、两个应用的 GUI 和 CLI、帮助及[一致性测试](../tests/integration/test_parity.py)。比对两端 `--formats`，覆盖透明度、透明处 RGB 和不支持的变体。Studio 需明确说明拒绝原因。无法重编码时 Archive 需保留原始字节。禁止对 JPEG 再做有损编码。
2. **像素编码** — 保持现有模式编号和码流标识稳定。不兼容的码流使用新标识。同步更新 Studio 调度、菜单与[评分](../src/engine/image/services/scores.hpp)、CLI 帮助、[解码库源文件清单](../src/decoder/sources.sh)、解码分派和相关构建脚本。若归档也要使用，还需更新其编码选择、读取逻辑与 `--codecs`。用新版 CLI 和 C 解码库读取旧版生成的文件。
3. **归档记录** — 保留既有 `Kind` 数值，同步更新索引读写、校验、解包、信息展示、GUI 标签及优化逻辑。不兼容变更需区分版本并注明最低读取版本。测试旧包、带依赖的单项提取、嵌套、损坏输入和优化无收益的情况。
4. **限制与加速** — 列目录时的结构判断应独立于可用内存。比较两端 `--limits` 时允许实时预算波动。用 `make test-large` 检查低内存回退与 16K，并用 CPU 验证 Metal 或 Direct3D 训练所得码流。性能测量见[基准测试规范](BENCHMARK.md)。
