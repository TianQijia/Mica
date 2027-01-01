<img src="assets/mica-studio.svg" width="56" alt="Mica Studio"> <img src="assets/mica-archive.svg" width="56" alt="Mica Archive">

# Mica · 云母

源码构建提供[统一命令行 `mica`](docs/MICA-CLI.md) 和 [C++ 预览接口](docs/MICA-VIEWER.md)。
用 `mica pack photo.gsc photo.png` 保留图片原件，用 `mica pack photos.gsa photos/` 创建归档。

[English](README.md) · [下载最新稳定版](https://github.com/TianQijia/Mica/releases/latest) · [从源码构建](docs/BUILD.md) · [QOI 基准](benchmark/)

Mica 是一组适用于 macOS 和 Windows 的离线工具，并提供 Linux x86-64 源码构建的独立命令行工具。**Mica Studio** 用于压缩和浏览单张图片，**Mica Archive** 用于打包文件夹并逐字节恢复原件。两款应用均有独立的命令行工具。

| 需求 | 推荐工具 | 还原内容 |
|---|---|---|
| 压缩或浏览单张图片 | Studio 1.6 · shc | 输出 PNG，保留解码后的 RGB 或 RGBA 像素、尺寸及全透明位置的 RGB |
| 保存原始图片、文档和目录 | Archive 1.7 · shpack | 原文件名、相对路径、完整文件字节和文件内的 EXIF、ICC 等元数据，逐文件核对 SHA-256 |
| 在自己的程序中解码 SHC | [C 解码库 1.3](src/decoder/shc.h) | 在调用方的缓冲区返回 RGB8 或非预乘 RGBA8 |

**需要保留原始文件时请选择 Archive。** Studio 生成的 .shc 保存解码后的像素，省略源文件容器、色彩配置及元数据。JPEG 先前已损失的画面细节无法恢复。重要文件建议保留原件和兼容的解码工具，先实际解压并校验。

**第二代原生命令行（源码构建）**支持 Apple 芯片 macOS（CPU、[Metal](docs/METAL.md)）、Windows x64（CPU、[CUDA](docs/CUDA.md)）与 Linux x86-64（CPU、CUDA），共享 GSC1/GSA1 格式。原生 SPD2 CPU 实现相同预测和熵编码；CUDA 运行时只需兼容 NVIDIA 驱动，无需安装 CUDA Toolkit。用 `shc devices` / `shpack devices` 查询可用后端，用 `--backend auto|cpu|metal|cuda` 或 `MICA_GPU` 明确选择。GSC1 默认逐字节还原原件，`--pixels` 指定 PNG 逐像素模式；`shpack pack --backend cpu out.gsa folder` 创建无损归档；`--fast` 偏重速度。[三平台构建、打包与验收](docs/CROSS_PLATFORM_VALIDATION.md)。已发布 v1.3.0 稳定包及第一代 SHC/SHPACK 命令语义不变；本次 Linux 仅 CLI。

## 下载与安装

打开[最新稳定版](https://github.com/TianQijia/Mica/releases/latest)，在 **Assets** 选择对应系统的文件。预编译程序可以离线运行。

| 系统 | 下载文件 | 内容 |
|---|---|---|
| Windows 10（1903 起）或 11，64 位 | `Mica-*-Windows-x64.zip` | 推荐。Studio、Archive、两个命令行程序和 64 位 C 解码 SDK |
| Windows 10（1903 起）或 11，32 位应用，需 SSE2 | `Mica-*-Windows-x86.zip` | 同一套工具及 32 位 C 解码 SDK |
| Apple 芯片 Mac，macOS 26+ | `Mica-*-macOS-arm64.pkg` | 同时安装两个图形应用 |
| 同上 | `Mica-Studio-*.zip`、`Mica-Archive-*.zip` | 按需下载单个应用 |
| 同上 | `Mica-CLI-*.zip` | 可独立使用的 shc、shpack 和第三方声明 |

**Windows** 请完整解压，双击 `Mica Studio.exe` 或 `Mica Archive.exe`。两个 ZIP 均含命令行工具 `shc.exe` 和 `shpack.exe`，请保留在应用同一目录。在 PowerShell 中运行 `.\shc.exe --devices` 可列出显卡。见 [Windows 使用与构建](docs/WINDOWS.md)。

**完整性与签名**　`SHA256SUMS.txt` 列出六个包的摘要。Windows 程序和 macOS 安装包未签名，Mac 应用与可执行文件使用本机临时签名，未经 Apple 公证。摘要只能校验文件内容。遇到 Gatekeeper 提示时请参阅 [Apple 说明](https://support.apple.com/zh-cn/102445)，也可[从源码构建](docs/BUILD.md)。

## macOS 图形界面安装与使用

1. 在访达中解压需要的 ZIP，把完整的 **Mica Studio.app** 或 **Mica Archive.app** 拖入「应用程序」。如需同时安装两个应用，也可以直接打开双应用 PKG 按提示安装。两种方法任选一种。
2. **Studio** 支持拖入静态图片或按 ⌘O 打开。保留默认的「自动选优」或手选编码，点击「压缩为 SHC…」。打开 .shc 后可点击「还原为 PNG…」。方向键和左侧缩略栏可切换同目录图片。
3. **Archive** 支持拖入文件夹或点击「新建归档」。日常选择「智能均衡」后另存为 .shpack。打开归档可选择「校验」「提取此项」或「全部解压」。「优化」会另存新包，原包保留。

## 如何选择编码

Studio 与 Archive 共用 26 项菜单。[Windows](benchmark/2026-12-30-windows-x64-rtx5060/menu.md) 和 [Mac](benchmark/2026-12-30-macos-m4/menu.md) 各用本平台的 QOI 实测，Windows 两种位宽和不同显卡共用 x64 参考分。省空间、压缩速度、打开速度均以 FUS1 为 100，越高越好。◆ 表示本平台 2,843 张全量实测的帕累托前沿，\* 表示 13 张抽样，— 表示自动选优或缺少本机实测。见[双端合表](benchmark/summary.md)。

TUR1、SPD1、双路选优、JPEG XL 和 WebP 都由 CPU 编码。MGD1、VIV1 和 HUE1 使用 GPU 训练，PYM1 和 PYF1 提供 CPU 与 GPU 两种实现。仅 CPU 时可用 21 项。Archive 可独立启用 GPU 跨图差值和 Zstandard 数据块试压。归档可用 CPU 解压。

### 选择像素编码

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

**归档并发**　在 macOS 的“并发任务”菜单或 Windows 的“并发”下拉框中选择自动或 1–8。自动取逻辑处理器数的一半，向下取整，最少 1、最多 6。与命令行 `--jobs N` 一样，这项设置限制打包、优化、校验和解压时的并发任务数。编码器还可能使用内部线程。智能均衡默认保留跨图搜索。勾选“独立 CPU”后使用 CPU 并关闭跨图引用。固定 SPD1 可运行 `shpack pack --cpu --jobs 5 --independent --codec speed out.shpack folder`。Studio 和 `shc` 仍按单张图片处理。

**版本兼容**　新版能打开旧文件。TUR1、QCH1 等新增归档码流需要 Archive 1.6，即使它们封装在 IMG1 内。含 JXL1 或 WBP1 码流的单图需要 Studio 1.5 或解码库 1.3，含这些码流的归档需要 Archive 1.4。给旧版用户分享单图时可以用 `shc pack fusion`。要转给旧版 Archive，请先解出原件，再用 `shpack pack --fast` 重新打包。优化已有归档可能保留新版码流。

独立打包后，可运行 `shpack optimize --cpu --jobs 5 --cross-image out.shpack optimized.shpack` 另存跨图优化包。二次优化没有节省空间时，新文件与原包逐字节相同。每次运行请使用新的输出文件名。

## macOS 命令行安装

把独立 CLI ZIP 和 SHA256SUMS.txt 下载到「下载」目录，保留原始 ZIP。在终端执行以下命令，先核对下载文件。

~~~sh
cd "$HOME/Downloads"
cli="$(awk '$2 ~ /^Mica-CLI-[0-9][A-Za-z0-9.-]*-macOS-arm64[.]zip$/ {print $2; exit}' SHA256SUMS.txt)"
test -n "$cli" && grep -F "  $cli" SHA256SUMS.txt | shasum -a 256 -c -
~~~

确认输出 OK 后，再解压并安装到当前用户目录。无需管理员权限。

~~~sh
stage="$(mktemp -d)"
ditto -x -k "$cli" "$stage"
mkdir -p "$HOME/.local/mica/bin"
install -m 755 "$stage/Mica-CLI/shc" "$stage/Mica-CLI/shpack" "$HOME/.local/mica/bin/"
for doc in LICENSE.txt THIRD-PARTY.txt PROVENANCE.md; do
  if [ -f "$stage/Mica-CLI/$doc" ]; then cp "$stage/Mica-CLI/$doc" "$HOME/.local/mica/"; fi
done
export PATH="$HOME/.local/mica/bin:$PATH"
shc --version
shpack --version
~~~

若希望新开的 zsh 终端也能直接运行命令，把上面 export 开头的一行加入 ~/.zshrc 一次即可。

如果已经安装图形应用或运行过 `make build`，可以改用源码目录中的 [scripts/install-cli.sh](scripts/install-cli.sh)。脚本优先查找已安装的应用，再查找本地构建的版本，并在 ~/.local/bin 创建调用应用内程序的启动脚本。将该目录加入 PATH，保留对应应用。移动应用后重新运行脚本。独立命令和启动脚本任选一种即可。

## 第一次压缩与还原

Windows 请参阅 [PowerShell 示例](docs/WINDOWS.md)。在 macOS 上，进入含 drawing.png 的目录后执行下列命令，输出会写入新建的临时目录，保留原图。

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

- 最后的 cmp 在文件字节一致时静默成功。打包文件夹时，把 shpack pack 的输入换成文件夹路径即可。单选一个目录时，其内部条目位于归档根目录。
- **shc info** 检查 SHC 档案结构和文件校验值，无需解码像素。**shc verify** 还会解码并校验颜色和透明通道。
- 目标文件和输出目录必须尚不存在。新建归档自动忽略各级 .DS_Store 文件，优化已有包时保留全部条目。两端均保留空目录及相对路径。macOS 保留基础权限位，Windows 映射只读属性。符号链接、文件系统时间、ACL、扩展属性及资源分支不随归档保存。
- **--max --budget 60** 给「极致压图」额外试压 60 秒。单次试压会完成后再检查预算，基础编码和校验另计。
- 用 **shc --formats** 或 **shpack --formats** 查看支持的静态图片格式。用 **--limits** 查询实时内存预算。内存充足时，Windows x64 和 Apple 芯片 Mac 支持 16K UHD 及 16,384 × 16,384 方图。单边最多 32,768 像素，总计最多 268,435,456 像素，单张输入图片最多 512 MiB。x86 图像预算最多 1,024 MiB，可处理的像素数更少。更大的文件可按普通文件归档。

换成自己的输入文件，就可以试试用 JPEG XL e3 压缩 WebP 图片，或在打包 BMP 时指定 WebP。用 `shpack info` 可查看最终采用的编码。

~~~sh
shc pack jxl photo.webp "$out/photo.shc"
shpack pack --codec webp "$out/sketch.shpack" sketch.bmp
shpack info "$out/sketch.shpack"
~~~

## 归档嵌套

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

## 开发与声明

[Windows](src/frontends/windows) 和 [macOS](src/frontends/macos) 前端各自包含命令行与图形界面入口。[后端](src/engine)按图像编解码、归档处理、GPU 后端和系统服务分组。[测试套件](tests)覆盖各组件及其集成路径。

有 GitHub 账号即可 [Fork Mica](https://github.com/TianQijia/Mica/fork) 并提交 PR，无需邀请。参与前请阅读[贡献指南](CONTRIBUTING.zh-CN.md)、[行为准则](CODE_OF_CONDUCT.md)和[安全问题私密报告方式](SECURITY.md)。

[构建与测试](docs/BUILD.md) · [架构](docs/ARCHITECTURE.md) · [性能测试](docs/BENCHMARK.md) · [发布流程](docs/RELEASING.md) · [版本记录](CHANGELOG.md)

Mica 自有源码采用 [MIT 许可证](LICENSE)。分发副本或实质性部分时，请保留版权和许可声明。开发过程中使用了 OpenAI Codex 辅助编程。第三方依赖的许可、模型权重、训练素材及可追溯的参考资料详见[第三方声明](THIRD-PARTY.md)和[来源记录](docs/PROVENANCE.md)。

This software is based in part on the work of the Independent JPEG Group.
