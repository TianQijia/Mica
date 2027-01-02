# Release history · 版本记录

## v2.0.0

**Mica 2 brings the archive browser and image tools together.** Open Mica on an Apple silicon Mac or Mica Viewer on Windows. Browse an archive, preview images in memory, select several files or folders and extract them in one operation. You can also create archives and batch-encode images from the same window.

- **Keep the original.** `mica pack photo.gsc photo.png` preserves the original file. `mica pack photos.gsa photos/` creates an archive. The optional `--pixels` mode for PNG preserves decoded pixels only. Use `mica verify` for a full check. Inspecting a header or listing an index does not verify the payload.
- **Choose a preset.** Standard uses adaptive PNG prediction when the estimated savings justify the work. Fast keeps the shorter search. Standard can take longer to encode and decode. Packing still verifies the completed archive before publishing it.
- **Large PNGs may stay at their original size.** To bound memory use, the exact PNG reconstruction path accepts up to 32 MiB of source files and 96 MiB of decoded scanlines per batch, including filter bytes. A single 7680 × 4320 RGBA8 image exceeds the scanline limit even if its PNG file is small. Available host or GPU memory can reduce the working limits further. In original mode, Mica can store the original bytes when reconstruction is unavailable or would not save space. Such files may add a little archive overhead. Extraction still checks SHA-256 and restores every byte. Use the default mode if you need the original file.
- **Pick a download.** Windows has x86 and x64 CPU packages and an x64 CUDA package. macOS 26+ offers the Apple silicon application ZIP or PKG and a separate CLI ZIP. Linux x86-64 offers CPU and CUDA command lines. CUDA requires a compatible NVIDIA driver. Use `mica --version` and `mica devices` to check your installation.
- **Compatibility.** GSC1 and GSA1 retain their existing wire formats. The CLI can read SHC and SHPACK1, and the standalone tools include `shc` and `shpack`. Keep your originals until you have verified the archive and tested extraction.

Check downloads against `SHA256SUMS.txt`. Windows executables and the macOS installer are unsigned. Mac applications and command lines use ad hoc signatures and are not notarized.

[Installation](https://github.com/TianQijia/Mica/blob/v2.0.0/README.md) · [CLI reference](https://github.com/TianQijia/Mica/blob/v2.0.0/docs/MICA-CLI.md) · [Third-party notices](https://github.com/TianQijia/Mica/blob/v2.0.0/THIRD-PARTY.md)

**Mica 2 把归档浏览和图片处理放进同一个窗口。** 在 Apple 芯片 Mac 上打开 Mica，在 Windows 上打开 Mica Viewer。可以浏览归档、按需在内存中预览图片、多选文件和目录一次提取，也可以新建归档和批量编码图片。

- **保留原件。** `mica pack photo.gsc photo.png` 保留原始文件，`mica pack photos.gsa photos/` 创建归档。PNG 可选的 `--pixels` 模式仅保留解码后的像素。查看头部或列出索引不会校验全部内容，完整检查请用 `mica verify`。
- **选择档位。** 标准档会根据预计收益为部分 PNG 调整预测和匹配深度，可能增加编解码耗时。快速档沿用原来的搜索策略。打包仍会回读校验，成功后才交付文件。
- **大 PNG 可能保持原有大小。** 为限制内存占用，PNG 原件重建每批最多接收 32 MiB 的源文件和 96 MiB 的解码扫描行数据（含每行过滤字节）。例如，一张 7680 × 4320 的 8 位 RGBA 图片即使 PNG 文件很小，解码后的行数据也已超限。主机内存或 GPU 可用预算较低时，实际可处理的批次还会缩小。原件模式下，无法重建或重建后没有空间收益时，Mica 可以直接保存原件，归档头和索引可能使总大小略有增加。提取时仍会核对 SHA-256，逐字节还原文件。需要保留原始文件时请使用默认模式。
- **选择安装包。** Windows 提供 x86、x64 CPU 版及 x64 CUDA 版。Apple 芯片 Mac 需要 macOS 26 或更高版本，应用可选 ZIP 或 PKG，另有独立命令行包。Linux x86-64 提供 CPU 和 CUDA 命令行包。CUDA 需要兼容的 NVIDIA 驱动。使用 `mica --version` 和 `mica devices` 查看版本与后端。
- **格式兼容。** GSC1 和 GSA1 的文件格式保持不变。统一命令行可读 SHC 和 SHPACK1，独立工具包保留 `shc` 和 `shpack`。请在验证归档并试提取之前保留原件。

请使用 `SHA256SUMS.txt` 核对下载文件。Windows 程序和 macOS 安装包未签名，Mac 应用和命令行使用本机临时签名，未经 Apple 公证。

[中文安装与使用](https://github.com/TianQijia/Mica/blob/v2.0.0/README.zh-CN.md) · [Windows](https://github.com/TianQijia/Mica/blob/v2.0.0/docs/WINDOWS.md) · [Linux](https://github.com/TianQijia/Mica/blob/v2.0.0/docs/LINUX.md)

## v1.3.0

**Windows x86 / x64 · macOS 26+ on Apple silicon · Studio 1.6 · Archive 1.7 · SHC decoder 1.3**

- Archive can now work on several independent files or large-file blocks at a time. The Windows and macOS versions of Archive let you choose Auto or 1–8 file tasks for packing, optimization, verification and extraction. Use `shpack --help` for the corresponding `--jobs N` options. Auto uses half the logical CPUs, rounded down and limited to 1–6. Memory limits may reduce concurrency.
- For a folder of unrelated images, choose Balanced and enable 独立 CPU, or run `shpack pack --cpu --independent --jobs 4 first.shpack pictures`. To try cross-image compression later, run `shpack optimize --cpu --cross-image --jobs 4 first.shpack second.shpack`. The original stays intact. If the second pass saves no space, the output is a byte-for-byte copy of the first archive.
- **Compatibility**　SHC, SRA1 and SHPACK1 are unchanged. Archive 1.6 can read the same streams. TUR1 and QCH1 still require Archive 1.6 or later, including streams inside IMG1. Studio and the decoder SDK are unchanged.

[Installation and usage](https://github.com/TianQijia/Mica/blob/v1.3.0/README.md) · [Archive changes and measurements](https://github.com/TianQijia/Mica/pull/14) · [Library credits](https://github.com/TianQijia/Mica/blob/v1.3.0/THIRD-PARTY.md)

- Archive 可并行处理独立文件和大文件的数据块。在 Windows 和 macOS 的归档界面中，可为打包、优化、校验和提取选择自动或 1–8 个并发任务，对应命令行的 `--jobs N`。自动取逻辑处理器数的一半，向下取整，最少 1、最多 6。内存不足时会减少并发。
- 处理关联较少的图片时，可在智能均衡中勾选“独立 CPU”，或运行 `shpack pack --cpu --independent --jobs 4 first.shpack pictures`。之后可用 `shpack optimize --cpu --cross-image --jobs 4 first.shpack second.shpack` 尝试跨图压缩。原包保持不变。若二次优化未节省空间，输出与原包逐字节相同。
- **兼容性**　SHC、SRA1 和 SHPACK1 格式不变。Archive 1.6 可读取相同的码流。使用 TUR1、QCH1 时仍需 Archive 1.6 或更高版本，包括封装在 IMG1 中的码流。Studio 和解码 SDK 版本不变。

[中文安装与使用](https://github.com/TianQijia/Mica/blob/v1.3.0/README.zh-CN.md) · [Windows 说明](https://github.com/TianQijia/Mica/blob/v1.3.0/docs/WINDOWS.md) · [并发实现与测试](https://github.com/TianQijia/Mica/pull/14)

Windows binaries and the macOS PKG are unsigned. Mac apps and CLIs use ad hoc signatures without Apple notarization. Windows 程序和 macOS 安装包未签名。Mac 应用与命令行程序使用本机临时签名，未经 Apple 公证。

## v1.2.0

**Windows x86 / x64 · macOS 26+ on Apple silicon · Studio 1.6 · Archive 1.6 · SHC decoder 1.3**

- Windows portable ZIPs include both native desktop apps, both CLIs and a matching C decoder SDK. Use x64 on 64-bit Windows. Keep the executables together after extraction.
- Windows and Mac share the codecs, file formats and verification code. Windows uses Direct3D 11 and supports NVIDIA, Intel and AMD device selection. Mac uses Metal. Both have CPU modes and now use the same fitting rule for large images.
- With compatible Windows codecs, Studio reads 8-bit straight alpha in HEIC, HEIF and AVIF from the native frame or a separate plane. If that plane is unavailable or the image contains an unsupported HDR gain map, Studio stops conversion. Archive can keep the original file.
- Both apps use five-row buffers for image prediction. Archive reduces PNG memory, accounts for cached references and reports progress within long encoding and verification steps. Studio uses one cloud icon and Archive uses three stacked clouds.
- Both apps share 26 options, including Auto, with separate [Windows and Mac QOI scores](https://github.com/TianQijia/Mica/blob/v1.2.0/benchmark/summary.md). Balanced times up to six candidates on your device. Maximum compares FUS1 and QCH1 Fine before optional trials.
- **Compatibility**　Existing files remain readable. New streams such as TUR1 or QCH1 in a package require Archive 1.6, including streams embedded in IMG1. To share with an older reader, repack the original files using `shpack pack --fast`. Optimizing an existing package can retain newer records.
- Thanks to [xinfzhang](https://github.com/xinfzhang) for [Windows path and GUI fixes](https://github.com/TianQijia/Mica/pull/11), [Direct3D improvements](https://github.com/TianQijia/Mica/pull/12) and [image compatibility fixes](https://github.com/TianQijia/Mica/pull/13).
- Both apps reject incomplete GIF canvases and use less memory for large BMPs. [QOI results](https://github.com/TianQijia/Mica/tree/v1.2.0/benchmark) now have a separate directory for each run. Run CPU benchmarks on demand in [GitHub Actions](https://github.com/TianQijia/Mica/actions/workflows/build.yml).

[Installation and usage](https://github.com/TianQijia/Mica/blob/v1.2.0/README.md) · [Library credits](https://github.com/TianQijia/Mica/blob/v1.2.0/THIRD-PARTY.md)

- Windows 提供 x86 和 x64 便携包，各含两款桌面应用、命令行工具和相应位宽的 C 解码 SDK。64 位系统优先选 x64，解压后保留目录结构。
- Windows 与 Mac 共用编解码算法、文件格式和校验代码。Windows 可选择支持 Direct3D 11 计算的 NVIDIA、Intel 和 AMD 显卡，Mac 使用 Metal。两端均可用 CPU，并统一了大图的 GPU 拟合规则。
- 在系统解码器支持时，Windows 可从 HEIC、HEIF 和 AVIF 的原生像素或独立平面读取 8 位非预乘透明度。若缺失声明的透明通道或遇到不支持的 HDR 增益图，Studio 会停止转换，Archive 仍能保存原件。
- 两款应用都用五行缓存降低像素预测的内存占用。Archive 复用 PNG 缓冲，修复低内存下跨图引用影响解压的问题，显示耗时较长的试压、回读进度和已用时间。Studio 图标是一朵云，Archive 是三朵叠云。
- 两端共用含自动选优在内的 26 项菜单，[Windows 与 Mac 各按本机数据打分](https://github.com/TianQijia/Mica/blob/v1.2.0/benchmark/summary.md)。保留极致快速。智能均衡按本机编解码总耗时从最多六个候选中选优，极致压图先比较 FUS1 与 QCH1 精细，再按预算试压。
- **兼容性**　新版可读旧文件。归档中使用 TUR1、QCH1 等新增编码时需要 Archive 1.6，包含封装在 IMG1 内的码流。分享给旧版用户时，请用 `shpack pack --fast` 从原件重新打包。优化已有归档可能保留新版记录。
- 感谢 [xinfzhang](https://github.com/xinfzhang) 贡献的 [Windows 路径和界面修复](https://github.com/TianQijia/Mica/pull/11)、[显卡改进](https://github.com/TianQijia/Mica/pull/12)和[图像兼容修复](https://github.com/TianQijia/Mica/pull/13)。
- 修复局部帧 GIF 误读并降低大幅 BMP 的内存占用。[QOI 实测](https://github.com/TianQijia/Mica/tree/v1.2.0/benchmark)按轮次独立存放，可在 [GitHub Actions](https://github.com/TianQijia/Mica/actions/workflows/build.yml) 手动运行 CPU 基准。

[中文安装与使用](https://github.com/TianQijia/Mica/blob/v1.2.0/README.zh-CN.md) · [Windows 说明](https://github.com/TianQijia/Mica/blob/v1.2.0/docs/WINDOWS.md)

Windows binaries and the Mac PKG are unsigned. Mac apps and CLIs use ad hoc signatures without Apple notarization. Windows 程序和 Mac 安装包未签名。Mac 应用与命令行程序使用本机临时签名，未经 Apple 公证。

## v1.1.0

**macOS 26+ · Apple silicon · Studio 1.5 · Archive 1.4 · libshc 1.3**

- Open still JPEG XL and WebP images in both apps and command-line tools. Choose lossless JPEG XL e1, e3, e7 or WebP z4 inside SHC and SHPACK. Studio exports PNG and Archive restores the original files.
- Studio now defaults to Auto. It samples up to 65,536 pixels and favors faster encoders within 2% of the smallest verified sample. Archive also offers a pixel codec selector when packing or optimizing.
- Reduced decoding copies and stack use, corrected memory checks and archive processing, and fixed command-line installation and packaging. Thanks to [xinfzhang](https://github.com/xinfzhang) for [#4](https://github.com/TianQijia/Mica/pull/4), [#5](https://github.com/TianQijia/Mica/pull/5) and [#6](https://github.com/TianQijia/Mica/pull/6). [#7](https://github.com/TianQijia/Mica/pull/7) adds follow-up fixes and regression coverage.
- Older files remain readable. New JXL1 and WBP1 streams require Studio 1.5 or libshc 1.3 for SHC and Archive 1.4 for SHPACK. To share with older installations, encode with `shc pack fusion` or repack the original files with `shpack pack --fast`.

[Install and use Mica](https://github.com/TianQijia/Mica/blob/v1.1.0/README.md) · [Library credits](https://github.com/TianQijia/Mica/blob/v1.1.0/THIRD-PARTY.md)

- 两个程序的图形界面和命令行都支持静态 JPEG XL、WebP 输入，可在 SHC 和 SHPACK 内使用无损 JPEG XL e1、e3、e7 或 WebP z4。Studio 还原为 PNG，Archive 逐字节还原原件。
- Studio 默认自动选优，最多试压 65,536 个像素，在通过校验且体积与最小值相差 2% 以内的方案中优先选编码更快的。Archive 新建和优化归档时可指定像素编码。
- 减少解码内存复制和栈占用，修复内存判断、归档并行与还原、命令行安装和打包问题。感谢 xinfzhang 提交三项修复。
- 新版可读旧文件。含 JXL1 或 WBP1 码流的单图需要 Studio 1.5 或 libshc 1.3，归档需要 Archive 1.4。与旧版共享时可用 `shc pack fusion`，或用 `shpack pack --fast` 将原件重新打包。

[中文安装与使用](https://github.com/TianQijia/Mica/blob/v1.1.0/README.zh-CN.md) · [第三方声明](https://github.com/TianQijia/Mica/blob/v1.1.0/THIRD-PARTY.md)

Apps and executables use ad hoc signatures. The PKG is unsigned. This release has no Apple notarization. 应用和命令行程序采用本机临时签名，PKG 未签名，未经 Apple 公证。

## v1.0.1

**macOS 26+ · Apple silicon · Studio 1.4 · Archive 1.3 · C ABI 1.2**

- Mica’s own source code now uses the [MIT License](https://github.com/TianQijia/Mica/blob/v1.0.1/LICENSE). Both apps, the installer and the CLI ZIP include the license, third-party notices and [provenance notes](https://github.com/TianQijia/Mica/blob/v1.0.1/docs/PROVENANCE.md).
- Added bilingual contributor, build, test, benchmark, security and release guides. Pull requests now run a macOS build, round trips and packaging checks. Version tags run the same checks before publication.
- No codec or file format changes. Apps and tools use ad hoc signatures. The PKG is unsigned. This release has no Apple notarization.

[Install the GUI or CLI](https://github.com/TianQijia/Mica/blob/v1.0.1/README.md) · [Library credits](https://github.com/TianQijia/Mica/blob/v1.0.1/THIRD-PARTY.md)

- Mica 自有源码采用 [MIT 许可证](https://github.com/TianQijia/Mica/blob/v1.0.1/LICENSE)。两个应用、安装包和命令行 ZIP 均附带许可、第三方声明及[来源记录](https://github.com/TianQijia/Mica/blob/v1.0.1/docs/PROVENANCE.md)。
- 补齐中英文贡献、构建、测试、性能评测、安全和发布指南。PR 会自动构建、往返验证并检查打包结果。发布版本标签会先执行相同检查。
- 本次未改动编解码算法或文件格式。应用和命令行程序使用本机临时签名，PKG 未签名，此版本未经 Apple 公证。

[图形界面与命令行安装说明](https://github.com/TianQijia/Mica/blob/v1.0.1/README.zh-CN.md) · [第三方声明](https://github.com/TianQijia/Mica/blob/v1.0.1/THIRD-PARTY.md)

## v1.0.0

First public Mica release for Apple silicon Macs running macOS 26 or later. The suite and its components have separate version numbers.

- Mica Studio 1.4 handles lossless SHC compression, transparent pixels, folder navigation and PNG export.
- Mica Archive 1.3 supports byte-exact SHPACK archives, selective extraction, optimization, and nested packages.
- Both tools have a standalone command-line build and a shared memory budget for large images. The native decoder exposes a version 1.2 C ABI.
- Downloads include a combined GUI installer, per-app ZIPs, a standalone CLI ZIP and SHA-256 checksums. Apps have ad hoc signatures. The installer is unsigned. This build has no Apple notarization.

Mica 首次公开发行，面向 macOS 26 或以上的 Apple 芯片 Mac。套件与子工具分别编号。

- Mica Studio 1.4 支持 SHC 无损压缩、透明像素、同目录浏览和还原 PNG。
- Mica Archive 1.3 支持逐字节还原、单项提取、旧包优化和嵌套归档。
- 两款工具均提供独立命令行版本，共用大图内存预算。原生解码库提供 1.2 版 C 接口。
- 下载包含双应用 PKG、每个应用的 ZIP、独立 CLI ZIP 及 SHA-256 校验文件。应用采用本机临时签名，安装器未签名，此版本未经 Apple 公证。
