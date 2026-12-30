<img src="assets/stamp.svg" width="56" alt="Mica 印章">

# Mica · 云母

[English](README.md) · [下载最新稳定版](https://github.com/TianQijia/Mica/releases/latest) · [从源码构建](docs/BUILD.md) · [QOI 基准](#qoi-基准)

Mica 是一组适用于 macOS 和 Windows 的离线工具。**Mica Studio** 用于压缩和浏览单张图片，**Mica Archive** 用于打包文件夹并逐字节恢复原件。两款应用均有独立的命令行工具。

| 需求 | 推荐工具 | 还原内容 |
|---|---|---|
| 压缩或浏览单张图片 | Studio 1.5 · shc | 输出 PNG，保留解码后的 RGB 或 RGBA 像素、尺寸及全透明位置的 RGB |
| 保存原始图片、文档和目录 | Archive 1.4 · shpack | 原文件名、相对路径、完整文件字节和文件内的 EXIF、ICC 等元数据，逐文件核对 SHA-256 |
| 在自己的程序中解码 SHC | [C 解码库 1.3](src/decoder/shc.h) | 在调用方的缓冲区返回 RGB8 或非预乘 RGBA8 |

**需要保留原始文件时请选择 Archive。** Studio 生成的 .shc 保存解码后的像素，省略源文件容器、色彩配置及元数据。JPEG 先前已损失的画面细节无法恢复。重要文件建议保留原件和兼容的解码工具，先实际解压并校验。

## Windows x64 和 x86

参阅 [Windows 使用与构建](docs/WINDOWS.md)。64 位电脑推荐 x64，另提供 32 位 x86 构建。解压便携包后，直接运行 `Mica Studio.exe` 或 `Mica Archive.exe`，保留同目录的 `shc.exe` 和 `shpack.exe`。在带 GPU 标记的压缩方式下可以选 NVIDIA 或 Intel 核显。命令行运行 `.\shc.exe --devices` 查看本机设备。

## macOS 下载

适用于 **Apple 芯片 Mac，macOS 26 或更高版本**。界面、内置帮助及大部分运行提示使用简体中文。预编译程序运行时无需 Homebrew、Python 或网络连接。

打开[最新稳定版](https://github.com/TianQijia/Mica/releases/latest)，在 **Assets** 中选择文件。星号代表版本号和平台。

| 下载 | 包内内容 |
|---|---|
| `Mica-Studio-*.zip` | 单图压缩、还原、同文件夹浏览 |
| `Mica-Archive-*.zip` | 新建、查看、校验、优化和解压 .shpack |
| `Mica-*.pkg` | 将两个图形应用装到 /Applications，保留原终端配置 |
| `Mica-CLI-*.zip` | 包含 shc、shpack 和第三方声明，可脱离图形应用运行 |
| `SHA256SUMS.txt` | 以上四份文件的 SHA-256 摘要 |

**签名说明。** 应用和可执行文件仅用本机临时签名，PKG 未签名。此版本没有 Developer ID 签名或 Apple 公证，macOS 可能拦截下载的应用或安装包。请参阅 [Apple 官方说明](https://support.apple.com/zh-cn/102445)，也可以[自行从源码构建](docs/BUILD.md)。摘要可用于核验文件完整性，开发者身份需通过可信签名核验。

## 图形界面安装与使用

1. 在访达中解压需要的 ZIP，把完整的 **Mica Studio.app** 或 **Mica Archive.app** 拖入「应用程序」。如需同时安装两个应用，也可以直接打开双应用 PKG 按提示安装。两种方法任选一种。
2. **Studio** 支持拖入静态图片或按 ⌘O 打开。保留默认的「自动选优」或手选编码，点击「压缩为 SHC…」。打开 .shc 后可点击「还原为 PNG…」。方向键和左侧缩略栏可切换同目录图片。
3. **Archive** 支持拖入文件夹或点击「新建归档」。日常选择「智能均衡」后另存为 .shpack。打开归档可选择「校验」「提取此项」或「全部解压」。「优化」会另存新包，原包保留。

### JPEG XL 和 WebP

两个程序的图形界面和命令行都能读取单帧 8 位 **.jxl** 和 **.webp**。在 Studio 的「压缩方式」里选编码，或在 Archive 新建、优化归档时选「像素编码」。选项控制 `.shc` 或 `.shpack` 内部的图片码流。Studio 还原为 PNG，Archive 保留完整原文件，遇到不适合重编码的图片会按普通文件保存。

| 选择 | Studio · `shc pack 模式` | Archive · `shpack pack --codec 模式` |
|---|---|---|
| 默认自动选优 | `auto` | `auto` |
| JPEG XL 极速 e1 / 快速 e3 / 高压缩 e7 | `jxl1` / `jxl` / `jxl7` | `jxl1` / `jxl` / `jxl7` |
| WebP 无损 z4，单边最多 16,383 像素 | `webp` | `webp` |
| FUS1 / SPD1 | `fusion` / `speed` | `fusion` / `speed` |

Studio 默认拿最多 65,536 个像素，让 FUS1、JPEG XL e1/e3 和 WebP 试压。通过像素校验且体积在最小值 2% 以内的候选里，谁编码快就选谁。抽样结果可能和整图不同。Archive 的「智能均衡」会让同类图片复用试压结果，再比较保留原文件所需的实际开销。「极致快速」跳过普通图片重编码。「极致优化」可在预算内多试几种编码，包括 e7。

**版本兼容**　新版能打开旧文件。含 JXL1 或 WBP1 码流的单图需要 Studio 1.5 或解码库 1.3，含这些码流的归档需要 Archive 1.4。给旧版用户分享单图时可以用 `shc pack fusion`。要转给旧版 Archive，可先解出原件，再用 `--fast` 重新打包。

## 命令行安装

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

进入含 drawing.png 的目录。以下命令会建立新的临时输出目录，保留原图。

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
- 目标文件和输出目录必须尚不存在。新建归档自动忽略各级 .DS_Store 文件，优化已有包时保留全部条目。支持空目录及文件和目录的基础权限位。符号链接、文件系统时间、ACL、扩展属性及资源分支不随归档保存。
- 默认使用「智能均衡」。**--fast** 跳过普通图片重编码。**--max --budget 60** 选择「极致优化」，给额外试压 60 秒。已经开始的单次试压会跑完，基础处理和校验也会占用时间。
- 用 **shc --formats** 或 **shpack --formats** 查看支持的静态图片格式。用 **--limits** 查询实时内存预算。内存充足时，两个工具均支持 16K UHD 及 16,384 × 16,384 方图。单边最多 32,768 像素，总计最多 268,435,456 像素，单张输入图片最多 512 MiB。更大的文件可按普通文件归档。大图建议使用新版阅读器。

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

## QOI 基准

Mica 采用公开的 [QOI Benchmark Suite](https://qoiformat.org/benchmark/) 作为图片对照基准。[原始数据包](https://qoiformat.org/benchmark/qoi_benchmark_suite.tar)实含 13 组共 2,848 张 PNG，覆盖照片、图标、截图、纹理等。换机复测可用[测试说明](docs/BENCHMARK.md)中的 SHA-256 和图片清单核对样本。Studio 单图比较无损像素，Archive 比较保留原文件和目录的整包。

## 开发与声明

有 GitHub 账号即可 [Fork Mica](https://github.com/TianQijia/Mica/fork) 并提交 PR，无需邀请。参与前请阅读[贡献指南](CONTRIBUTING.zh-CN.md)、[行为准则](CODE_OF_CONDUCT.md)和[安全问题私密报告方式](SECURITY.md)。

[构建与测试](docs/BUILD.md) · [架构](docs/ARCHITECTURE.md) · [性能测试](docs/BENCHMARK.md) · [发布流程](docs/RELEASING.md) · [版本记录](CHANGELOG.md)

Mica 自有源码采用 [MIT 许可证](LICENSE)。分发副本或实质性部分时，请保留版权和许可声明。开发过程中使用了 OpenAI Codex 辅助编程。第三方依赖的许可、模型权重、训练素材及可追溯的参考资料详见[第三方声明](THIRD-PARTY.md)和[来源记录](docs/PROVENANCE.md)。

This software is based in part on the work of the Independent JPEG Group.
