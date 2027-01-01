# Mica for Windows · Windows 使用与构建

**首次使用请解压整个 ZIP，打开 `Mica Viewer.exe`。** 请保留同目录中的其他程序和 decoder 子目录。版本号见随包的 VERSION。下载后可在 PowerShell 中运行 `Get-FileHash .\Mica-*.zip -Algorithm SHA256`，将文件名和散列值与发布目录的 SHA256SUMS.txt 逐项核对。

| 文件名结尾 | 使用场景 |
|---|---|
| Windows-x64.zip | 64 位 Windows，Viewer 和新版 CLI 使用 CPU。 |
| Windows-x86.zip | 32 位 Windows 或需要 32 位解码 SDK 的应用，处理器须支持 SSE2。 |
| Windows-x64-CUDA.zip | 64 位 Windows 和兼容的 NVIDIA 显卡。Viewer 和新版 CLI 可选 CUDA 或 CPU。 |

目标系统为 Windows 10 1903 及以上或 Windows 11。便携包无需安装 Python、编译工具或 CUDA Toolkit。CUDA 计算需要能加载内嵌程序的 NVIDIA 驱动和计算能力至少为 7.5 的设备。程序未签名。所有版本均保留兼容应用和同位宽的 SHC 解码 SDK。

## Viewer 与统一命令行

在 Viewer 中打开 GSA 可浏览、搜索和勾选多个文件或文件夹，双击图片可预览。需要原件时选择提取或导出。打开 GSC 后可查看头部信息、校验并导出。预览成功不等同于完整校验。创建归档时可选择标准或快速，两个档位都保留原件。图片编码默认保留原件，选择“仅保留像素”后导出的 PNG 文件字节和元数据可能改变。

在程序目录中打开 PowerShell。下面的命令分别演示单图和归档操作，请把路径换成自己的文件，并为输出选择尚不存在的新位置。

~~~powershell
.\mica.exe --version
.\mica.exe devices --backend cpu
.\mica.exe pack .\photo.gsc .\photo.png
.\mica.exe inspect --json .\photo.gsc
.\mica.exe unpack .\photo.gsc .\copy.png
.\mica.exe pack --jobs 4 .\backup.gsa .\pictures
.\mica.exe list --json .\backup.gsa
.\mica.exe verify .\backup.gsa
.\mica.exe unpack .\backup.gsa .\selected album/ cover.jpg
~~~

归档内的路径以清单为准。省略成员名会提取全部文件。只读 inspect 和 list 不需要打开 GPU，也不会校验整个内容。更多参数见 [Mica CLI](MICA-CLI.md)。

使用 CUDA 包时，可先在 PowerShell 中运行 `.\mica.exe devices --backend cuda`，再用 `.\mica.exe pack --backend cuda --fast .\quick.gsa .\pictures` 测试。自动模式可在没有可用 CUDA 设备时选择 CPU，明确选择 CUDA 后设备不可用会报错。普通文件可能全程使用 CPU。界面中的“已调度”是截至当前提交的工作数，完成数和已处理字节只统计成功的工作。总进度由后台报告，已用时间独立刷新。

## 兼容程序和 SHC SDK

| 使用场景 | 打开的程序 | 操作 |
|---|---|---|
| 压缩、查看单张图 | `Mica Studio.exe` | 拖入图片或按 Ctrl+O，选择压缩方式，按 Ctrl+S 保存。打开 SHC 后可校验并还原为 PNG。方向键切换同目录图片，滚轮缩放，拖动平移。 |
| 原样保存文件和文件夹 | `Mica Archive.exe` | 拖入文件夹或添加多个文件，选择归档方式后保存。打开 SHPACK 后可搜索、校验、提取选中项、全部解压，或将优化结果另存。 |
| 脚本、批量作业 | `shc.exe`、`shpack.exe` | 在解压目录中打开 PowerShell。两个 GUI 均会调用同目录的命令行工具，请保留它们。 |
| 在应用里读 SHC | `decoder` 子目录 | 用相同位宽的 `shc.h`、`shc.lib`、`shc.dll` 和示例 `example.c`。三个 C 接口直接返回信息或像素，无 GPU 依赖。 |

Studio 保留解码后的 RGB 或非预乘 RGBA 像素，包括透明处的 RGB。它不保留原始容器、EXIF 或 ICC。**需要还原源文件时用 Archive。** 归档包含相对路径、空目录、文件内容和 SHA-256。Windows 将基本权限映射为只读属性，不保留 ACL、时间戳、备用数据流或其他扩展属性。新归档跳过 `.DS_Store` 文件。

在 `decoder` 目录中，用对应位宽的 Visual Studio 开发者命令提示符执行 `cl example.c shc.lib`。如果用 LLVM-MinGW，按 SDK 位宽选择编译器。

| SDK | LLVM-MinGW |
|---|---|
| x86 | `i686-w64-mingw32-clang -municode example.c shc.lib -o example.exe` |
| x64 | `x86_64-w64-mingw32-clang -municode example.c shc.lib -o example.exe` |

示例使用宽字符文件名，向标准输出写入原始像素。可在 `cmd.exe` 中运行 `example.exe image.shc --rgba > pixels.rgba` 保存二进制结果。

## 选择归档并发数

兼容版 Archive 的“并发”控制打包、优化、校验和提取任务数。自动取逻辑处理器数的一半，向下取整并限制在 1–6。可以手选 1–8，对应命令行的 `--jobs N`。编码器还可能使用内部线程。内存紧张时可降低并发数。

智能均衡默认会寻找跨图引用。勾选“独立 CPU”可让图片分开处理。命令行支持分两步完成，先执行 `shpack pack --cpu --independent --jobs 4 first.shpack pictures`，需要进一步减小体积时再执行 `shpack optimize --cpu --cross-image --jobs 4 first.shpack second.shpack`。原包保持不变。

## Studio 和 Archive 的 Direct3D 选项

Studio 自动选优使用 CPU。在“压缩方式”中选带 GPU 标记的选项后即可指定设备。Archive 支持相同的 26 项，含自动选优和 5 个 GPU 选项。仅 CPU 时有 21 项。两款应用的 x86 和 x64 版均采用 [Windows x64 实测](https://github.com/TianQijia/Mica/blob/v1.2.0/benchmark/2026-12-30-windows-x64-rtx5060/menu.md)。更换显卡不会切换参考分。◆ 按 Windows 全量结果计算，\* 代表 13 张抽样，— 代表自动选优或缺少 Windows 数据。

Windows 使用 Direct3D 11 计算着色器，需要硬件功能级别 11.0 或更高以及对应位宽的驱动。自动选择优先系统高性能独立显卡（按 DXGI 高性能首选项与专用显存排序），再尝试核显或其他兼容硬件。无可用显卡时，自动模式仍可使用 CPU。显式请求的 GPU 模式在设备不可用时会报错。训练模式下，不足 1,024 像素的小图可直接走整数预测。

| 模式或功能 | GPU 参与的部分 | 读取方式 |
|---|---|---|
| `shc pack gpufit`、`vivid`、`hue` | MGD1、VIV1、HUE1 的逐图拟合 | 权重写入码流，CPU 整数解码 |
| `shc pack gpu`、`fastgpu` | PYM1、PYF1 的整数网络推理 | 默认 CPU，`shc unpack gpu` 或 `shc verify gpu` 可用 GPU |
| `shpack pack --codec gpufit` | 适合重编码的图片可用 MGD1。归档仍会比较保留原件的成本 | CPU 还原并检查原始字节 |
| `shpack pack --gpu-zstd` | 对 256 KiB 至 2 MiB 的普通数据块查找匹配。CPU 生成并回读标准 Zstandard 帧 | CPU 解压 |

**Archive 三档**　极致快速只处理数据块。智能均衡比较 SPD1、FUS1、DIC1、HUE1、VIV1 和 TUR1 的抽样编解码总时间，CPU 模式跳过 HUE1 和 VIV1。极致压图从双路选优开始。后两档可手选像素编码。CPU 编码仍可用显卡辅助跨图差值，GPU 试压 Zstandard 由单独的复选框控制。运行 `shpack --gpu-features` 可查看可用功能。使用新编码的包需要 Archive 1.6。给旧版用户分享时，可从原件执行 `shpack pack --fast`，优化旧包可能保留新版编码。

**大图进度**　例如，状态栏显示“核对 PNG 3/8 · 42%”时，程序正在用第三套候选参数核对原图的压缩数据。这里的百分比只指这一轮核对。右侧显示整包进度和已用时间。图片像素数、输入压缩方式、试压档位和内存预算都会影响耗时。只需尽快保存原件时，选“极致快速”或使用 `shpack pack --fast`。

在 PowerShell 中，可用 `MICA_GPU` 对当前会话的命令行工具指定 `auto`、`nvidia`、`amd`、`intel`、`cpu` 或 `--devices` 显示的设备编号。`[active]` 表示该进程选中的设备，实际计算由编码模式决定。原有 `metal`、`fastmetal`、`metalfit` 名称分别兼容 `gpu`、`fastgpu`、`gpufit`。图形界面以窗口内的设备选择为准。

~~~powershell
.\shc.exe --devices
.\shpack.exe --limits
$env:MICA_GPU = 'intel'
.\shc.exe --devices
.\shc.exe pack gpufit .\drawing.png .\drawing.shc
.\shc.exe verify .\drawing.shc
.\shc.exe unpack .\drawing.shc .\restored.png

$env:MICA_GPU = 'nvidia'
.\shpack.exe pack --progress --gpu --gpu-zstd .\pictures.shpack .\pictures
.\shpack.exe list .\pictures.shpack
.\shpack.exe verify .\pictures.shpack
.\shpack.exe unpack .\pictures.shpack .\restored
Remove-Item Env:MICA_GPU
~~~

把示例路径换成自己的文件和目录，输出路径必须尚不存在。无 GPU 时使用 `shc pack auto` 和 `shpack pack --cpu`。`shpack info` 输出 JSON，`shpack list --tsv` 输出制表符分隔的清单。`shc --help` 和 `shpack --help` 显示全部选项。

## 兼容应用的图片与路径限制

- `shc --formats` 和 `shpack --formats` 列出相同的候选扩展名。PNG、JPEG、WebP、JPEG XL 和常见 BMP 使用共用读取器。GIF、TIFF、部分 BMP、HEIC、HEIF 和 AVIF 通过 Windows Imaging Component 读取。HEIF 系列是否可用取决于系统安装的 HEIF、HEVC 或 AV1 扩展及图片特性。
- Studio 可读取单帧 8 位 HEIC、HEIF 和 AVIF 的独立透明通道。对于非预乘的透明图，程序向系统分别请求颜色和透明度，合并后再编码。若系统未提供所需的透明平面，Studio 会明确报错，避免把半透明或透明区域保存成不透明。
- 目前不支持动画、高位深、局部画面 GIF、预乘透明度，以及含不支持的深度图或增益图的 HEIF 文件。可用 Archive 原样归档这些文件。
- 图像格式上限为单边 32,768、总计 268,435,456 像素，图片输入和 SHC 文件各不超过 512 MiB。x64 会根据可用物理内存、提交额度和地址空间调整预算。x86 的图像工作预算最多 1,024 MiB，扣除保留空间和文件缓冲后通常低于 2,936 万像素。用 `--limits` 查看实时值，`SHC_MEMORY_BUDGET_MIB` 只能下调预算。普通归档文件按块读写，支持超过 4 GiB 的偏移。
- CLI 使用 Unicode 路径和 UTF-8 输出。目录树不跟随符号链接、目录联接或应用执行链接。来自其他平台的归档可能含 Windows 保留名、末尾空格或大小写冲突，解压会报错并撤销暂存，不会自作主张改名或覆盖已有内容。

## 从源码构建

在 64 位 Windows 上使用 Python 3.12 和系统自带的 `curl.exe`。在仓库根目录执行以下命令，`--arch` 可填 `x64`、`x86` 或 `both`。

~~~powershell
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r scripts\windows-requirements.txt
.\.venv\Scripts\python.exe scripts\build-windows.py --arch both --test --package
.\.venv\Scripts\python.exe scripts\build-windows.py --arch x64 --cuda --package
~~~

首次运行会在 `build` 下下载并校验 LLVM-MinGW、NASM 和静态编解码库源码。构建期用系统的 D3DCompiler 将 HLSL 编译为内嵌字节码。`-j 4` 可降低构建并行度。各架构在 `build/windows-x64/bin` 或 `build/windows-x86/bin` 输出程序。`--package` 在 `dist/windows` 中生成便携目录、ZIP 和校验文件。无需全局安装工具链。

CUDA 构建会用项目锁定的 NVRTC 编译器嵌入 PTX 和 75、80、86、89、90、100、120 七种目标架构的原生模块。程序在 `build/cuda-x64/bin`，便携目录、ZIP 和校验文件在 `dist/cuda`。构建 CUDA 包可以使用没有 NVIDIA 显卡的 Windows 主机，只有 CUDA 版的 `--test` 和 `--backend cuda` 运行测试需要真机。

打包程序会从临时解压目录核对架构、版本、图标、动态库依赖和各个命令行入口。保留构建目录，使用下面的命令复验 SDK、兼容程序、两档归档以及 Viewer。实际使用 NVIDIA 的测试请将最后一行的 `cpu` 改成 `cuda`。

~~~powershell
$v = (Get-Content VERSION -Raw).Trim()
foreach ($arch in 'x86','x64') {
    .\.venv\Scripts\python.exe -B -X utf8 tests\windows\test_package.py "dist/windows/Mica-$v-Windows-$arch.zip" --backend cpu
}
.\.venv\Scripts\python.exe -B -X utf8 tests\windows\test_package.py "dist/cuda/Mica-$v-Windows-x64-CUDA.zip" --backend cpu
~~~

`--test` 会检查图像与原件回读、损坏输入、中文路径、大文件偏移、CPU 回退和可用的显卡。图形测试在独立的临时桌面运行，不可用时跳过。`--arch both --test` 还会验证两种位宽之间的交叉读取。要覆盖可选的 HEIC 和 AVIF 测试，请先在测试环境安装 `pillow-heif` 和所需 Windows 图像扩展，再设置 `$env:MICA_TEST_WIC_EXTENSIONS = '1'`。大图压力测试可在有足够内存和 GPU 的 x64 主机上另行运行。

~~~powershell
$env:SHC_CLI = "$PWD\build\windows-x64\bin\shc.exe"
$env:SHPACK_CLI = "$PWD\build\windows-x64\bin\shpack.exe"
.\.venv\Scripts\python.exe -X utf8 tests\integration\test_large_images.py --square
~~~

## English quick start

Use Windows 10 (1903+) or 11. Choose the **x64** ZIP on 64-bit Windows, or **x86** for a 32-bit process with SSE2. For a supported NVIDIA GPU, choose the x64 CUDA ZIP. Extract the whole folder and open `Mica Viewer.exe`. Use `.\mica.exe --version` and `.\mica.exe devices --backend cpu` to check the CLI. Viewer and the unified CLI preserve original image and archive bytes by default. See [Mica CLI](MICA-CLI.md) for examples.

Keep `shc.exe` beside Studio and `shpack.exe` beside Archive. Studio stores decoded pixels and exports PNG. Archive preserves original bytes and relative paths. The separate `decoder` directory contains a CPU-only C SDK for the matching architecture.

Choose a GPU-labelled Studio mode or enable GPU trials in Archive. For the CLI, run `.\shc.exe --devices` and set `MICA_GPU` to `auto`, `nvidia`, `amd`, `intel`, `cpu` or a listed index. HEIC, HEIF and AVIF depend on the installed Windows codecs. Studio reads a separate 8-bit straight alpha plane when present. It refuses conversion if Windows cannot supply that plane. Archive can still preserve the original file. The PowerShell commands above build, test and package both architectures locally.
