<img src="assets/mica-archive.svg" width="56" alt="Mica">

# Mica 2.0.0 · 云母

[English](README.md) · [下载](https://github.com/TianQijia/Mica/releases) · [命令行手册](docs/MICA-CLI.md) · [从源码构建](docs/BUILD.md)

Mica 可以离线使用。在 Windows 打开 **Mica Viewer**，在 macOS 打开 **Mica**，就能浏览归档、预览图片、按需提取文件，也能创建归档或批量编码图片。Windows、macOS 和 Linux x86-64 共用一套 `mica` 命令。

| 想保留什么 | 命令 | 可以还原什么 |
|---|---|---|
| 单张图片原件 | `mica pack photo.gsc photo.png` | 原文件的全部字节，包括嵌入的元数据和色彩配置 |
| 包含图片、文档等文件的目录 | `mica pack photos.gsa photos/` | 完整文件内容、相对路径和空目录 |
| 仅保留 PNG 解码后的像素 | `mica pack --pixels pixels.gsc photo.png` | 像素相同的 PNG。此模式无法恢复原文件字节 |

**备份时请选择默认的原件模式或 GSA 归档。** 请先保留源文件，完成校验并实际还原后再处理原件。2.0.0 延续 GSC1 和 GSA1 格式，已有的 SHC 和 SHPACK1 文件仍可读取。详见[旧版工具](#旧版工具)。

## 下载与安装

在 [v2.0.0 发布页](https://github.com/TianQijia/Mica/releases/tag/v2.0.0) 的 **Assets** 中选择对应系统的文件。八个下载包共用一份 `SHA256SUMS.txt`。请一并下载，在解压或安装前核对所选文件名对应的 SHA-256。桌面界面和多数提示使用简体中文。

| 平台 | 下载文件 | 用途 |
|---|---|---|
| Windows 10（1903 起）或 11，x64 | `Mica-2.0.0-Windows-x64.zip` | 常用的 64 位 CPU 版 |
| 配备兼容 NVIDIA 显卡的 Windows x64 | `Mica-2.0.0-Windows-x64-CUDA.zip` | 支持 CPU 和 CUDA |
| Windows x86，需 SSE2 | `Mica-2.0.0-Windows-x86.zip` | 32 位 CPU 工具及 SDK |
| Apple 芯片 Mac，macOS 26+ | `Mica-2.0.0-macOS-arm64.zip` | 解压后拖放安装 `Mica.app` |
| Apple 芯片 Mac，macOS 26+ | `Mica-2.0.0-macOS-arm64.pkg` | 用安装器安装同一款 `Mica.app` |
| Apple 芯片 Mac，macOS 26+ | `Mica-CLI-2.0.0-macOS-arm64.zip` | 独立命令行工具 |
| Linux x86-64 | `Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz` | CPU 命令行工具 |
| 配备兼容 NVIDIA 显卡的 Linux x86-64 | `Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz` | 支持 CPU 和 CUDA 的命令行工具 |

**Windows**　完整解压 ZIP 到新文件夹，双击 `Mica Viewer.exe`。请将配套的 `mica.exe`、`shc.exe`、`shpack.exe` 和旧版应用 `Mica Studio.exe`、`Mica Archive.exe` 保留在同一目录。每个 ZIP 还包含对应位宽的 SHC 解码 SDK。在解压目录打开 PowerShell，运行 `.\mica.exe --version` 查看版本。详见 [Windows 指南](docs/WINDOWS.md)。

**macOS**　桌面应用有两种安装方式，任选一种即可。解压应用 ZIP，将完整的 `Mica.app` 拖入「应用程序」，或打开 PKG 按提示安装。两种方式安装的应用都内嵌 `mica` 命令。如遇系统安全提示，请参阅 [Apple 说明](https://support.apple.com/zh-cn/102445)。

**macOS 独立命令行**　如果只需要命令行工具，或还需要兼容命令 `shc` 和 `shpack`，请解压 CLI ZIP，在含三个程序的目录打开终端，运行 `./mica --version`。这些命令可以独立于桌面应用运行。macOS 2.0.0 不再提供单独的 Studio 或 Archive 应用下载。

**Linux**　面向 Ubuntu 24.04 x86-64 构建，仅提供命令行工具。解压所选的 tar.gz 包，在解压目录内运行 `./mica --version`。所需共享库及版本列在包内的 `RUNTIME-LIBRARIES.txt` 中。详见 [Linux 指南](docs/LINUX.md)。

CUDA 版需要兼容的 NVIDIA 驱动，运行时无需安装 CUDA Toolkit。用 `mica devices` 查看可用后端。指定 CPU 可用 `--backend cpu`，在 Apple 芯片 Mac 上用 `--backend metal`，在支持 CUDA 的版本中用 `--backend cuda`。

## 使用桌面应用

- 拖入 `.gsa` 归档或 `.gsc` 图片，也可按 Windows 的 Ctrl+O 或 macOS 的 ⌘O 打开。按空格预览图片，按 Esc 返回。预览归档内的图片时，应用直接在内存中读取，无需先解压到磁盘。
- 在归档中勾选想提取的文件和目录，核对范围后选择一个新目录。**没有勾选任何条目时会提取全部内容。** 移动焦点预览其他图片不会改变勾选范围。
- 按 Ctrl+N 或 ⌘N 新建归档。要为每张图片分别生成 GSC 文件，Windows 按 Ctrl+E，macOS 按 ⇧⌘N。保留默认的原件模式，日后即可导出原始文件。
- 用「校验」检查文件内容。打开 GSC 时首先读取文件头，仅预览图片不能确认完整原件已通过校验。

## 第一次压缩与还原

以下示例假设 `mica` 已在 `PATH` 中。如果直接在程序目录运行，PowerShell 中把 `mica` 换成 `.\mica.exe`，macOS 或 Linux 终端中换成 `./mica`。在 macOS 和 Linux 上也可以先在程序目录运行 `export PATH="$PWD:$PATH"`，再切换到工作目录。此设置仅在当前终端会话中生效。

假设工作目录中有一个 `photos` 文件夹，里面有 `cover.png` 和一个名为 `album` 的子目录。请为输出选择新路径，Mica 会拒绝覆盖已有文件或目录。**打包时先写输出路径，还原时先写输入路径。**

~~~sh
mica --version
mica devices
mica pack cover.gsc photos/cover.png
mica inspect --json cover.gsc
mica verify cover.gsc
mica unpack cover.gsc restored-cover.png
~~~

创建归档，检查内容，然后按需提取两个条目或还原整个目录。

~~~sh
mica pack --jobs 4 --progress photos.gsa photos/
mica list photos.gsa
mica verify photos.gsa
mica unpack photos.gsa selected cover.png album
mica unpack photos.gsa restored
~~~

单个输入目录的内容位于归档根目录，所以这里按列表中的相对路径填写 `cover.png` 和 `album`。GSA 条目名区分大小写。选择目录会包含其全部子项，重复选择或父子重叠只提取一次。如果有非法或不存在的条目，整次操作失败，不会留下部分输出。按需提取只校验选中的文件，完整检查归档请运行 `verify`。

要为目录和子目录中的每张受支持图片分别生成一个 GSC 文件，可以使用批量模式。

~~~sh
mica pack --batch frames photos/
mica unpack --batch frames restored-images
~~~

`inspect` 和 `list` 读取元数据时无需初始化 GPU，且不做完整内容校验。`--fast` 可减少打包时的试压，`--jobs` 可指定 1 至 8 个并发任务。更多选项、JSON 和进度记录见[命令行手册](docs/MICA-CLI.md)。

GSA 保留文件内容和名称，跳过 `.DS_Store`，拒绝符号链接。文件时间戳、ACL、扩展属性及资源分支不随归档保存。格式限制与权限处理见 [GSA1](docs/GSA1.md)。

## 旧版工具

`mica` 可以查看、校验和还原旧版 SHC 图片与 SHPACK1 归档，也能列出 SHPACK1 的条目。SHC 导出为 PNG。旧归档每次最多选择一个文件或目录，不指定条目则提取全部内容。

~~~sh
mica unpack drawing.shc drawing.png
mica list art.shpack
mica verify art.shpack
mica unpack art.shpack old-files
~~~

**Mica Studio** 和 **Mica Archive** 是第一代图形应用，对应的兼容命令 `shc` 和 `shpack` 保留原有语法。在程序中读取 SHC 像素可用 [C 解码库](src/decoder/shc.h)。接入 GSC 和 GSA 请参阅 [C++ 查看器接口](docs/MICA-VIEWER.md)和[单图接口](docs/MICA-IMAGE-API.md)。

<details>
<summary>第一代 Studio、Archive、shc 和 shpack 使用指南</summary>

下列设置和示例适用于原有的 `.shc` 和 `.shpack` 工作流。Studio 保存解码后的 RGB 或 RGBA 像素，包括全透明位置的 RGB，省略原文件容器和色彩配置。Archive 还原完整原文件并核对 SHA-256。

### 旧版编码选择

Studio 与 Archive 共用 26 项菜单。[Windows](benchmark/2026-12-30-windows-x64-rtx5060/menu.md) 和 [Mac](benchmark/2026-12-30-macos-m4/menu.md) 各用本平台的 QOI 实测，Windows 两种位宽和不同显卡共用 x64 参考分。省空间、压缩速度、打开速度均以 FUS1 为 100，越高越好。◆ 表示本平台 2,843 张全量实测的帕累托前沿，\* 表示 13 张抽样，— 表示自动选优或缺少本机实测。见[双端合表](benchmark/summary.md)。

TUR1、SPD1、双路选优、JPEG XL 和 WebP 都由 CPU 编码。MGD1、VIV1 和 HUE1 使用 GPU 训练，PYM1 和 PYF1 提供 CPU 与 GPU 两种实现。仅 CPU 时可用 21 项。Archive 可独立启用 GPU 跨图差值和 Zstandard 数据块试压。归档可用 CPU 解压。

#### 选择像素编码

两个程序的图形界面和命令行都能读取单帧 8 位 **.jxl** 和 **.webp**。在 Studio 的「压缩方式」里选编码，或在 Archive 新建、优化归档时选「像素编码」。选项控制 `.shc` 或 `.shpack` 内部的图片码流。Studio 还原为 PNG，Archive 保留完整原文件，遇到不适合重编码的图片会按普通文件保存。

| 选择 | Studio · `shc pack 模式` | Archive · `shpack pack --codec 模式` |
|---|---|---|
| 默认自动选优 | `auto` | `auto` |
| JPEG XL 极速 e1 / 快速 e3 / 高压缩 e7 | `jxl1` / `jxl` / `jxl7` | `jxl1` / `jxl` / `jxl7` |
| WebP 无损 z4，单边最多 16,383 像素 | `webp` | `webp` |
| TUR1 / SPD1 / 双路选优 | `turbo` / `speed` / `archive` | `turbo` / `speed` / `archive` |
| FUS1 / DIC1 | `fusion` / `dict` | `fusion` / `dict` |
| MGD1 / VIV1 / HUE1 | `gpufit` / `vivid` / `hue` | `gpufit` / `vivid` / `hue` |

执行 `shpack --codecs` 可查看全部选项。Studio 自动选优最多取 65,536 个像素，试压 TUR1、SPD1、FUS1、JPEG XL e1/e3 和 WebP。回读一致且体积在最小值 2% 以内的候选里，优先选择编码更快的。

| Archive 档位 | 命令行 | 自动选优策略 |
|---|---|---|
| 极致快速 | `--fast` | 跳过图片重编码，只处理原文件数据块 |
| **智能均衡** | 默认 | 抽样比较 SPD1、FUS1、DIC1、HUE1、VIV1、TUR1，选编解码总时间最短的方案 |
| 极致压图 | `--max` | 先用双路选优比较 FUS1 与 QCH1 精细，预算内继续试压 |

后两档可用 `--codec` 手选编码。Archive 会比较计入还原数据后的代价，仍可能选择普通文件存储。

**归档并发**　在 macOS 的“并发任务”菜单或 Windows 的“并发”下拉框中选择自动或 1–8。自动取逻辑处理器数的一半，向下取整，最少 1、最多 6。与命令行 `--jobs N` 一样，这项设置限制打包、优化、校验和解压时的并发任务数。编码器还可能使用内部线程。智能均衡默认保留跨图搜索。勾选“独立 CPU”后使用 CPU 并关闭跨图引用。固定 SPD1 可运行 `shpack pack --cpu --jobs 5 --independent --codec speed out.shpack folder`。在 SHC 模式下，Studio 和 `shc` 每次处理一张图片。

**旧版读取要求**　TUR1、QCH1 等归档码流需要 Archive 1.6，即使它们封装在 IMG1 内。含 JXL1 或 WBP1 码流的单图需要 Studio 1.5 或解码库 1.3，含这些码流的归档需要 Archive 1.4。给旧版用户分享单图时可以用 `shc pack fusion`。要转给旧版 Archive，请先解出原件，再用 `shpack pack --fast` 重新打包。优化已有归档可能保留新版码流。

独立打包后，可运行 `shpack optimize --cpu --jobs 5 --cross-image out.shpack optimized.shpack` 另存跨图优化包。二次优化没有节省空间时，新文件与原包逐字节相同。每次运行请使用新的输出文件名。

### 旧版命令示例

以下示例使用原有兼容命令。请在 macOS 或 Linux 终端中进入包含 `drawing.png` 的目录。

~~~sh
out="$(mktemp -d)"
shc pack auto drawing.png "$out/drawing.shc"
shc info "$out/drawing.shc"
shc verify "$out/drawing.shc"
shc unpack "$out/drawing.shc" "$out/preview.png"

shpack pack --progress "$out/art.shpack" drawing.png
shpack list "$out/art.shpack"
shpack verify "$out/art.shpack"
shpack optimize "$out/art.shpack" "$out/smaller.shpack" --max --budget 60
shpack unpack "$out/smaller.shpack" "$out/restored"
cmp drawing.png "$out/restored/drawing.png"
~~~

最后的 `cmp` 在文件字节一致时静默成功。`shc info` 检查结构和文件校验值，`shc verify` 还会解码并校验像素。旧版 `shpack` 的 `--max --budget 60` 允许额外试压 60 秒，基础编码、校验及正在进行的试压可能需要更多时间。用 `shc --formats` 或 `shpack --formats` 查看支持的静态图片格式，用 `--limits` 查询内存预算。

### 旧版归档嵌套

已有的 .shc 和 .shpack 都可以放入另一个 .shpack。请点「新建归档」并选中内层包。单独拖入一个 .shpack 会直接打开它。外层会将内层归档当作完整文件保存，解压时逐层操作。已压缩的数据再次压缩时，空间收益可能很小。如需确认内层包的内容也完好，应对它另做校验。

接着上面的例子，将原包和单图一起放入新包。

~~~sh
shpack pack "$out/collection.shpack" "$out/art.shpack" "$out/drawing.shc"
shpack unpack "$out/collection.shpack" "$out/level1"
cmp "$out/art.shpack" "$out/level1/art.shpack"
shpack verify "$out/level1/art.shpack"
shpack unpack "$out/level1/art.shpack" "$out/level2"
cmp drawing.png "$out/level2/drawing.png"
~~~

</details>

## 开发与声明

[Windows](src/frontends/windows) 和 [macOS](src/frontends/macos) 前端各自包含命令行与图形界面入口。[Linux](src/frontends/linux) 提供命令行入口。[后端](src/engine)按图像编解码、归档处理、GPU 后端和系统服务分组。[测试套件](tests)覆盖各组件及其集成路径。

有 GitHub 账号即可 [Fork Mica](https://github.com/TianQijia/Mica/fork) 并提交 PR，无需邀请。参与前请阅读[贡献指南](CONTRIBUTING.zh-CN.md)、[行为准则](CODE_OF_CONDUCT.md)和[安全问题私密报告方式](SECURITY.md)。

[构建与测试](docs/BUILD.md) · [架构](docs/ARCHITECTURE.md) · [性能测试](docs/BENCHMARK.md) · [发布流程](docs/RELEASING.md) · [版本记录](CHANGELOG.md)

Mica 自有源码采用 [MIT 许可证](LICENSE)。分发副本或实质性部分时，请保留版权和许可声明。开发过程中使用了 OpenAI Codex 辅助编程。第三方依赖的许可、模型权重、训练素材及可追溯的参考资料详见[第三方声明](THIRD-PARTY.md)和[来源记录](docs/PROVENANCE.md)。

This software is based in part on the work of the Independent JPEG Group.
