<img src="assets/stamp.svg" width="56" alt="Mica 印章">

# Mica · 云母

[English](README.md) · [下载 v1.0.1](https://github.com/TianQijia/Mica/releases/tag/v1.0.1) · [从源码构建](docs/BUILD.md)

Mica 是一组离线 Mac 工具。**Mica Studio** 用于压缩和浏览单张图片，**Mica Archive** 用于打包文件夹并逐字节恢复原件。两个程序可以单独安装，也可以只下载命令行工具。

| 需求 | 推荐工具 | 还原内容 |
|---|---|---|
| 压缩或浏览单张图片 | Studio 1.4 · shc | 输出 PNG，保留解码后的 RGB 或 RGBA 像素、尺寸及全透明位置的 RGB |
| 保存原始图片、文档和目录 | Archive 1.3 · shpack | 原文件名、相对路径、完整文件字节和文件内的 EXIF、ICC 等元数据，逐文件核对 SHA-256 |
| 在自己的程序中解码 SHC | [C 解码库 1.2](src/decoder/shc.h) | 在调用方的缓冲区返回 RGB8 或非预乘 RGBA8 |

**需要保留原始文件时请选择 Archive。** Studio 生成的 .shc 保存解码后的像素，省略源文件容器、色彩配置及元数据。JPEG 先前已损失的画面细节无法恢复。重要文件建议保留原件和兼容的解码工具，先实际解压并校验。

## 选择下载项

适用于 **Apple 芯片 Mac，macOS 26 或更高版本**。界面、内置帮助及大部分运行提示使用简体中文。预编译程序运行时无需 Homebrew、Python 或网络连接。

| 下载 | 包内内容 |
|---|---|
| [Mica Studio](https://github.com/TianQijia/Mica/releases/download/v1.0.1/Mica-Studio-1.4-macOS-arm64.zip) | 单图压缩、还原、同文件夹浏览 |
| [Mica Archive](https://github.com/TianQijia/Mica/releases/download/v1.0.1/Mica-Archive-1.3-macOS-arm64.zip) | 新建、查看、校验、优化和解压 .shpack |
| [双应用 PKG 安装包](https://github.com/TianQijia/Mica/releases/download/v1.0.1/Mica-1.0.1-macOS-arm64.pkg) | 将两个图形应用装到 /Applications，保留原终端配置 |
| [独立命令行 ZIP](https://github.com/TianQijia/Mica/releases/download/v1.0.1/Mica-CLI-1.0.1-macOS-arm64.zip) | 包含 shc、shpack 和第三方声明，可脱离图形应用运行 |
| [SHA256SUMS.txt](https://github.com/TianQijia/Mica/releases/download/v1.0.1/SHA256SUMS.txt) | 以上四份文件的 SHA-256 摘要 |

**签名说明。** 应用和可执行文件仅用本机临时签名，PKG 未签名。此版本没有 Developer ID 签名或 Apple 公证，macOS 可能拦截下载的应用或安装包。请参阅 [Apple 官方说明](https://support.apple.com/zh-cn/102445)，也可以[自行从源码构建](docs/BUILD.md)。摘要可用于核验文件完整性，开发者身份需通过可信签名核验。

## 图形界面安装与使用

1. 在访达中解压需要的 ZIP，把完整的 **Mica Studio.app** 或 **Mica Archive.app** 拖入「应用程序」。如需同时安装两个应用，也可以直接打开双应用 PKG 按提示安装。两种方法任选一种。
2. **Studio** 支持拖入静态图片或按 ⌘O 打开。保留默认的 FUS1，点击「压缩为 SHC…」。打开 .shc 后可点击「还原为 PNG…」。方向键和左侧缩略栏可切换同目录图片。
3. **Archive** 支持拖入文件夹或点击「新建归档」。日常选择「智能均衡」后另存为 .shpack。打开归档可选择「校验」「提取此项」或「全部解压」。「优化」会另存新包，原包保留。

## 命令行安装

把独立 CLI ZIP 和 SHA256SUMS.txt 下载到「下载」目录，保留原始 ZIP。在终端执行以下命令，先核对下载文件。

~~~sh
cd "$HOME/Downloads"
grep '  Mica-CLI-1.0.1-macOS-arm64.zip$' SHA256SUMS.txt | shasum -a 256 -c -
~~~

确认输出 OK 后，再解压并安装到当前用户目录。无需管理员权限。

~~~sh
stage="$(mktemp -d)"
ditto -x -k Mica-CLI-1.0.1-macOS-arm64.zip "$stage"
mkdir -p "$HOME/.local/mica/bin"
install -m 755 "$stage/Mica-CLI/shc" "$stage/Mica-CLI/shpack" "$HOME/.local/mica/bin/"
cp "$stage/Mica-CLI/"{LICENSE.txt,THIRD-PARTY.txt,PROVENANCE.md} "$HOME/.local/mica/"
export PATH="$HOME/.local/mica/bin:$PATH"
shc --version
shpack --version
~~~

若希望新开的 zsh 终端也能直接运行命令，把上面 export 开头的一行加入 ~/.zshrc 一次即可。

如果已经安装图形应用，可以改用源码目录中的 [scripts/install-cli.sh](scripts/install-cli.sh)。运行后，它会在 ~/.local/bin 创建调用应用内程序的启动脚本。将该目录加入 PATH，保留对应应用。移动应用后重新运行脚本。独立命令和启动脚本任选一种即可。

## 第一次压缩与还原

进入含 drawing.png 的目录。以下命令会建立新的临时输出目录，保留原图。

~~~sh
out="$(mktemp -d)"
shc pack fusion drawing.png "$out/drawing.shc"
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
- 目标文件和输出目录必须尚不存在。新建归档自动忽略各级 .DS_Store 文件，优化已有包时保留全部条目。支持空目录及文件基础权限位。符号链接、文件系统时间、ACL、扩展属性及资源分支不随归档保存。
- 默认使用「智能均衡」。**--fast** 跳过普通图片重编码。**--max --budget 60** 选择「极致优化」，给额外试压 60 秒。已经开始的单次试压会跑完，基础处理和校验也会占用时间。
- 用 **shc --formats** 或 **shpack --formats** 查看支持的静态图片格式。用 **--limits** 查询实时内存预算。内存充足时，两个工具均支持 16K UHD 及 16,384 × 16,384 方图。单边最多 32,768 像素，总计最多 268,435,456 像素，单张输入图片最多 512 MiB。更大的文件可按普通文件归档。大图建议使用新版阅读器。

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

**代码语言占比 · v1.0.1 · 按源码字节统计**

C++ 60.66% · Objective-C++ 29.60% · Python 6.06% · Shell 3.11% · C 0.52% · Makefile 0.05%

编解码核心主要使用 C++。AppKit 界面、Image I/O 与 Metal 调用使用 Objective-C++。Python 和 Shell 用于测试与打包。[查看当前语言字节数](https://api.github.com/repos/TianQijia/Mica/languages)

有 GitHub 账号即可 [Fork Mica](https://github.com/TianQijia/Mica/fork) 并提交 PR，无需邀请。参与前请阅读[贡献指南](CONTRIBUTING.zh-CN.md)、[行为准则](CODE_OF_CONDUCT.md)和[安全问题私密报告方式](SECURITY.md)。

[构建与测试](docs/BUILD.md) · [架构](docs/ARCHITECTURE.md) · [性能测试](docs/BENCHMARK.md) · [发布流程](docs/RELEASING.md) · [版本记录](CHANGELOG.md)

Mica 自有源码采用 [MIT 许可证](LICENSE)。分发副本或实质性部分时，请保留版权和许可声明。开发过程中使用了 OpenAI Codex 辅助编程。第三方依赖的许可、模型权重、训练素材及可追溯的参考资料详见[第三方声明](THIRD-PARTY.md)和[来源记录](docs/PROVENANCE.md)。

This software is based in part on the work of the Independent JPEG Group.
