<img src="assets/mica-archive.svg" width="56" alt="Mica">

# Mica 2.0.0 · 云母

[English](README.md) · [下载发行版](https://github.com/TianQijia/Mica/releases) · [命令行手册](docs/MICA-CLI.md) · [架构设计](docs/ARCHITECTURE.md) · [从源码构建](docs/BUILD.md)

Mica 是一款离线运行的无损文件归档、图像压缩与桌面端归档浏览工具，支持 Windows、Apple 芯片 macOS 与 Linux x86-64。

默认的原件模式可以**逐字节还原原始文件，并校验 SHA-256**。对于支持的图像，Mica 可以单独压缩像素，再记录重建原文件所需的信息。例如，PNG 重建配方能还原原始 DEFLATE 比特流和分块边界。压缩收益取决于输入文件。

**SPD2 CPU**、**Apple Metal** 与 **NVIDIA CUDA** 三套计算后端共享完全一致的 `GSC1`（单图）与 `GSA1`（多文件归档）格式规范。

## 三种保存模式与还原边界

在清理任何源文件前，请务必确认所选模式的还原语义：

| 模式 | 命令示例 | 可还原的数据 | 适用场景 |
|---|---|---|---|
| **单图逐字节无损**（`.gsc` 默认） | `mica pack photo.gsc photo.png` | 原文件的每一个字节，含原始分块、EXIF、ICC 色彩配置、行填充字节 | 单独压缩归档 PNG、BMP、TIFF、JPEG 原件，要求恢复后文件哈希完全不变 |
| **目录与混合文件归档**（`.gsa`） | `mica pack backup.gsa project/` | 所有原文件字节、相对目录层级、空目录及基础读写/执行权限 | 混合打包图片素材、文档、代码与已压缩音视频或压缩包 |
| **PNG 像素无损**（`--pixels`） | `mica pack --pixels view.gsc photo.png` | 解码后的 8 位非预乘 RGB/RGBA 像素（含 `alpha = 0` 处的隐藏 RGB）及兼容的 PNG 附加块 | 仅需像素一致与更小体积；**无法恢复原 PNG 文件字节与原始 SHA-256** |

> **数据完整性提示：** 请在运行 `mica verify`（或桌面端「校验」）并实际测试解包还原前保留源文件。`mica inspect`、`mica list` 以及桌面端打开文件读取头部/目录索引均**不会**校验完整数据载荷。

## 核心技术特性与适用场景

- **面向容器结构的逐字节图像重建：**
  - **PNG 原件重建（`GPB1` / `MPR1`）：** 解开 `IDAT` 并分离行滤波器字节，对像素通道进行预测编码，同时基于确定性 LZ77 匹配预测器仅记录原始压缩器的少量差异决策，解包时精确回放原始 `DEFLATE` 比特流与分块边界。
  - **未压缩 BMP（`BMP1`）与经典 8 位条带 TIFF（`TIF1`）：** 保留完整文件头、IFD 偏移、非单调条带顺序、行对齐填充与尾部字节，仅对原始像素区做可逆压缩。
  - **基线 JPEG 无损熵转码（`JER1`，CPU）：** 不做 IDCT 与重量化，直接将霍夫曼扫描流可逆转码为上下文自适应区间编码（单图 `.gsc` 默认开启，`.gsa` 归档可通过 `--cpu-jpeg` 显式开启）。
- **混合归档智能分流（`.gsa`）：** 按文件头部签名识别 JPEG、WebP、AVIF、HEIC、MP4、ZIP、Zstd、7z 及常见压缩音频，直接原样直存（`CPU-STORE`），避免无效的二次压缩；普通文档与源码走多线程 `CPU-ZSTD` 分块压缩，纯文档归档全程不会初始化 GPU。
- **内存级桌面浏览与按需提取：** Windows 端 **Mica Viewer** 与 macOS 端 **Mica** 支持直接浏览 `.gsa` 目录树，在内存中快速预览归档内图片（无需解压落盘），并支持多选文件或文件夹一次提取。
- **原子暂存与发布：** 打包与解包均在目标卷建立独占暂存目录，完成 SHA-256 核验（新建 `.gsa` 归档还会在落盘后重新打开并完整回读校验）后才原子提交；拒绝覆盖已有文件或目录，出错自动清理暂存文件。

## GPU 加速范围、限制与回退机制

Mica 为 `GSC1` 与 `GSA1` 提供 **Metal**（Apple 芯片 Mac，需 `MTLGPUFamilyApple7+` 及二级参数缓冲）和 **CUDA**（64 位 Windows 与 Linux，需计算能力 7.5+ 的 NVIDIA 显卡与兼容驱动，运行时**无需**安装 CUDA Toolkit）硬件加速。

- **GPU 加速的操作：** 图像空间预测、逐图加权最小二乘预测器拟合、32 路波前交错 rANS 熵编解码、PNG `DEFLATE` 块扫描/并行解压/比特流回放、行滤波、TIFF 条带收集与回填，以及设备端批量 SHA-256 校验。
- **保留在 CPU 的操作：** 文件读写、跨平台路径规范化、普通文件 `CPU-ZSTD` / `CPU-STORE` 数据块、基线 JPEG `JER1` 熵转码、归档索引校验及原子文件发布。
- **回退机制：**
  - 默认 `--backend auto` 会优先选用可用的 Metal 或 CUDA；**仅当系统无兼容 GPU 或驱动初始化不可用时**，自动回退至多线程 `SPD2 CPU` 后端。
  - 一旦选定 GPU 开始处理数据，运行期出现的设备异常或校验失败会立即中止任务并清理暂存输出，不会静默降级掩盖错误。
  - 显式指定 `--backend cuda` 或 `--backend metal` 时，若设备不可用将直接报错退出。
- **批次与内存上限：** 在 `.gsa` 归档中，每个 PNG 原件重建批次（`GPB1`）的上限为 **32 MiB** 源文件与 **96 MiB** 解码滤波扫描行（例如单张 8K `7680 × 4320` RGBA8 图片即使 PNG 很小，展开行数据也超过 96 MiB，会自动按原文件字节直存并照常核验 SHA-256）。CUDA 默认显存预算为 `min(50% 总显存, 75% 空闲显存)`，Metal 为推荐工作集的 `50%`，可通过环境变量 `MICA_CUDA_MEMORY_MIB` 或 `MICA_METAL_MEMORY_MIB` 下调。

## 平台支持与下载安装

前往 [v2.0.0 发布页](https://github.com/TianQijia/Mica/releases/tag/v2.0.0) 下载对应安装包与共用的 `SHA256SUMS.txt`，解压或安装前请先核对所选文件的 SHA-256。

| 平台 | 发行包文件名 | 包含组件 | 计算后端 |
|---|---|---|---|
| Windows 10 (1903+) / 11 x64 | `Mica-2.0.0-Windows-x64.zip` | `Mica Viewer.exe`、`mica.exe`、第一代兼容应用与 CLI、x64 SHC C 解码 SDK | SPD2 CPU（旧版 SHC/SHPACK 支持 D3D11） |
| Windows 10 (1903+) / 11 x64 (NVIDIA) | `Mica-2.0.0-Windows-x64-CUDA.zip` | 同 Windows x64，内嵌预编译 CUDA 内核 | CUDA (sm_75+) + SPD2 CPU |
| Windows x86（需 SSE2） | `Mica-2.0.0-Windows-x86.zip` | 32 位 Viewer、CLI、兼容应用及 x86 SHC C 解码 SDK | SPD2 CPU（32 位内存预算 ≤ 1 GiB） |
| macOS 26+（Apple 芯片） | `Mica-2.0.0-macOS-arm64.zip` / `.pkg` | `Mica.app`（内嵌 `Contents/Helpers/mica` 命令行） | Metal + SPD2 CPU |
| macOS 26+（Apple 芯片独立 CLI） | `Mica-CLI-2.0.0-macOS-arm64.zip` | 独立命令行 `mica`、`shc`、`shpack` | Metal + SPD2 CPU |
| Linux x86-64（Ubuntu 24.04+ ABI） | `Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz` | 独立命令行 `mica`、`shc`、`shpack` | SPD2 CPU |
| Linux x86-64（NVIDIA） | `Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz` | 独立命令行 `mica`、`shc`、`shpack`（内嵌 CUDA 内核） | CUDA (sm_75+) + SPD2 CPU |

**安装说明：**
- **签名状态：** Windows 可执行文件与 macOS `.pkg` 未做商业代码签名；macOS 应用与命令行采用本地临时签名（ad-hoc），未经 Apple 公证（若遇安全拦截请参考 [Apple Gatekeeper 说明](https://support.apple.com/zh-cn/102445)）。
- **Windows：** 将整个 ZIP 完整解压到新文件夹，双击 `Mica Viewer.exe` 或在 PowerShell 中调用 `.\mica.exe`，请勿拆分同目录程序与 `decoder/` 子目录。详见 [docs/WINDOWS.md](docs/WINDOWS.md)。
- **macOS：** 解压应用 ZIP 将 `Mica.app` 拖入「应用程序」，或直接运行 `.pkg`。如需独立使用终端工具或 `shc` / `shpack` 兼容命令，可下载 CLI ZIP（或在源码目录执行 `./scripts/install-cli.sh mica` 链接应用内嵌 CLI）。
- **Linux：** 解压 `.tar.gz` 后查看 `RUNTIME-LIBRARIES.txt`（需兼容 Ubuntu 24.04 的 glibc、OpenSSL 3 与 ICU 74），在目录内运行 `./mica --version`。详见 [docs/LINUX.md](docs/LINUX.md)。

## 快速入门（命令行）

以下示例假设 `mica` 已加入 `PATH`（在程序目录直接运行时，PowerShell 请替换为 `.\mica.exe`，macOS / Linux 请替换为 `./mica`）。所有输出路径必须尚不存在。

**参数顺序约定：** `mica pack` 先写**输出路径**再写输入路径；`mica unpack` 先写**输入路径**再写输出路径。

### 1. 查看版本与可用计算设备

~~~sh
mica --version
mica devices
~~~

### 2. 单张图片原件压缩与还原（`.gsc`）

~~~sh
mica pack cover.gsc photos/cover.png
mica inspect --json cover.gsc
mica verify cover.gsc
mica unpack cover.gsc restored-cover.png
~~~

若仅需保留 PNG 解码像素，可使用 `--pixels`。导出文件的大小和哈希值可能与原件不同。

~~~sh
mica pack --pixels preview.gsc photos/cover.png
mica unpack preview.gsc exported.png
~~~

### 3. 目录归档、完整性校验与按需提取（`.gsa`）

~~~sh
# 标准档打包，使用 4 个并发工作线程并显示进度
mica pack --jobs 4 --progress photos.gsa photos/

# 快速档减少低收益试压；或使用 --cpu-jpeg 开启基线 JPEG 深度无损转码
mica pack --fast --jobs 4 quick.gsa photos/

# 查看归档清单（无需初始化 GPU，不校验文件载荷）
mica list photos.gsa

# 校验归档索引、重建结果和每个文件的 SHA-256
mica verify photos.gsa

# 按区分大小写的相对路径提取指定文件/子目录，省略条目名则整包解出
mica unpack photos.gsa selected-out cover.png album
mica unpack photos.gsa full-out
~~~

传入单个目录（`photos/`）时，归档根目录直接存放该目录的内容（如 `cover.png`、`album/...`）；传入多个路径时保留各自顶层名称。各平台的[路径冲突检查](docs/GSA1.md)有差异，跨平台使用时请避免仅大小写或 Unicode 规范化形式不同的同名条目。GSA 归档自动跳过 `.DS_Store` 并拒绝符号链接，不保存文件系统时间戳、ACL 与扩展属性。

### 4. 目录树批量单图转换

~~~sh
mica pack --batch frames-out photos/
mica unpack --batch frames-out restored-photos
~~~

关于 `--backend cpu|metal|cuda`、JSON 输出字段及脚本调用的 `SHPACK_PROGRESS=1` 进度协议，请参阅[命令行手册](docs/MICA-CLI.md)。

## 桌面应用操作要点

- **打开与内存预览：** 将 `.gsa` 或 `.gsc` 拖入 **Mica Viewer**（Windows）或 **Mica**（macOS），或按 `Ctrl+O` / `⌘O` 打开。选中图片按 `Space` 直接在内存中预览，按 `Esc` 返回列表。
- **勾选与提取：** 勾选需要提取的文件或文件夹；上下移动焦点预览图片不会改变已勾选集合。**未勾选任何条目时，点击提取会将整包完整解出**到所选新目录。
- **新建任务：** 按 `Ctrl+N` / `⌘N` 新建 `.gsa` 归档；按 `Ctrl+E`（Windows）或 `⇧⌘N`（macOS）批量生成独立 `.gsc` 文件。需要日后恢复原始文件时，请保持默认的「保留原件」模式。
- **完整性校验：** 点击界面「校验」（Windows `F5` / macOS `⌘K`）对整个文件或选中项执行完整回读校验。

## 第一代格式兼容（`SHC` 与 `SHPACK1`）

`mica` 统一命令行可直接查看、校验和解包第一代 `.shc` 像素图像与 `.shpack`（`SHPACK1`）归档：

~~~sh
mica inspect drawing.shc
mica unpack drawing.shc drawing.png
mica list legacy.shpack
mica verify legacy.shpack
mica unpack legacy.shpack restored-dir
~~~

独立 CLI 包与 Windows 发行包中仍随附原有的 `shc`、`shpack` 命令（Windows 包还保留 `Mica Studio.exe`、`Mica Archive.exe` 及纯 CPU 的 [SHC C 解码 SDK](src/decoder/shc.h)），便于兼容既有脚本与 `.shpack` 跨图差分优化（`shpack optimize --cross-image`）。第一代 26 项像素编码菜单、Direct3D 11 / Metal 逐图神经网络拟合及评分基准详见[架构说明](docs/ARCHITECTURE.md)、[Windows 指南](docs/WINDOWS.md)与[基准测试合表](benchmark/summary.md)。

## 技术文档与开发索引

- **格式规范与原理：** [系统架构](docs/ARCHITECTURE.md) · [GSA1 归档格式](docs/GSA1.md) · [GSC1 原件记录](docs/GSC1-SOURCE.md) · [MPR1 PNG DEFLATE 回放](docs/MPR1.md) · [GSM1 PNG 元数据](docs/GSC1-METADATA.md)
- **接口与平台指南：** [Mica CLI 手册](docs/MICA-CLI.md) · [C++ 查看器接口](docs/MICA-VIEWER.md) · [单图 C++ 接口](docs/MICA-IMAGE-API.md) · [macOS Metal](docs/METAL.md) · [Windows CUDA](docs/CUDA.md) · [Linux 指南](docs/LINUX.md)
- **测试与基准评测：** [构建与测试](docs/BUILD.md) · [跨平台互操作验证](docs/CROSS_PLATFORM_VALIDATION.md) · [标准验证语料库](docs/MICA-CORPUS.md) · [基准测试规范](docs/BENCHMARK.md) · [实测报告索引](benchmark/README.md)
- **协作与版本管理：** [贡献指南](CONTRIBUTING.zh-CN.md) · [发布流程](docs/RELEASING.md) · [版本记录](CHANGELOG.md) · [安全策略](SECURITY.md) · [行为准则](CODE_OF_CONDUCT.md)

## 许可证与声明

Mica 自有源码与文档采用 [MIT 许可证](LICENSE) 发布。项目开发过程中使用了 OpenAI Codex 辅助编程。第三方依赖库许可、旧版内嵌模型权重及研究参考文献详见[第三方声明](THIRD-PARTY.md)与[来源记录](docs/PROVENANCE.md)。

This software is based in part on the work of the Independent JPEG Group.
