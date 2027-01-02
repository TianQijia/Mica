# Windows x64 · Mica 2 CUDA

[使用方法 · Quick start](CUDA-CLI.md) · [Apple silicon Metal](METAL.md) · [构建 Windows 版](WINDOWS.md) · [基准方法](BENCHMARK.md) · [第三方声明](../THIRD-PARTY.md)

Windows CUDA 和 macOS Metal 共用 GSC1 编解码核心，两端可[互读](../tests/cuda/INTEROP.md)。单图和归档默认保留完整原件，单张 PNG 可通过 `--pixels` 仅保留像素。两个入口都可以在打包时添加 `--fast`，同一个解码器按文件头读取两档结果。旧版 SHC、SRA1 和 SHPACK1 命令保持兼容。使用新版 Mica Viewer 或 `mica` 读取 GSC1 和 GSA1。第一代 GUI 和 SHC 解码 SDK 支持其原有格式。请保留原件和对应版本的阅读器。

| 目标 | 统一命令（`mica`） / 兼容命令 | 解包得到 |
|---|---|---|
| 单张图（默认保留原件） | `mica pack image.gsc input.png`（或 `shc pack gsc1 input.png image.gsc`） | 原文件的全部字节、元数据与 SHA-256 |
| 单张 PNG（仅像素） | `mica pack --pixels image.gsc input.png`（或 `shc pack gsc1 --pixels input.png image.gsc`） | 尺寸与直通 RGB/RGBA8 像素（含透明处隐藏颜色）及兼容 PNG 元数据块 |
| 文件和目录 | `mica pack --jobs 5 backup.gsa pictures`（或 `shpack pack --cuda --jobs 5 backup.gsa pictures`） | 原文件字节、相对路径、空目录和只读属性 |

`--pixels` 模式读取静态 PNG（包括低位深灰度/索引、tRNS 与 Adam7，16 位和动画会报错），输入与重建 PNG 各限 512 MiB；导出的新 PNG 使用 GPU 自适应行滤波和主机 zlib 快速压缩，兼容元数据块按原样保留（详见 [GSC1-METADATA.md](GSC1-METADATA.md)），但文件字节与 SHA-256 会变化。需要逐字节恢复原始文件时请使用默认原件模式或 GSA 归档。归档跳过 `.DS_Store`，不保存时间戳和 ACL。

## 构建、打包和检查

按 [Windows 构建指南](WINDOWS.md) 安装 x64 Python 3.12 及 [Python 依赖](../scripts/windows-requirements.txt)，在仓库根目录运行以下 PowerShell 命令。

~~~powershell
python -B scripts/build-windows.py --arch x64 --cuda --benchmark --test --package
$bin = "$PWD\build\cuda-x64\bin"
& "$bin\shc.exe" --cuda-devices
& "$bin\shc.exe" --cuda-check
& "$bin\shpack.exe" --cuda-check
~~~

便携包和 SHA-256 清单在 `dist/cuda/`。运行时使用系统安装的 NVIDIA 驱动。仅构建时用 [NVRTC 12.9.86](https://pypi.org/project/nvidia-cuda-nvrtc-cu12/12.9.86/)，首次下载会核对 SHA-256。已有安装可把 `MICA_NVRTC_DIR` 指向同时含匹配的 `nvrtc64_120_0.dll` 和 `nvrtc-builtins64_129.dll` 的目录。无 GPU 的构建机可省略 `--test`，打包仍会解压核对目标架构、内嵌模块以及旧命令能否启动。

**设备要求**为计算能力 7.5 及以上。程序优先加载适配的 sm_75、80、86、89、90、100、120 原生模块，另带 compute_75 PTX。无需显卡固件版本相同。驱动需能加载对应机器码或编译 PTX 8.8。参见 [NVIDIA 二进制兼容性说明](https://docs.nvidia.com/cuda/blackwell-compatibility-guide/index.html)及 [PTX 与驱动版本要求](https://docs.nvidia.com/deploy/cuda-compatibility/minor-version-compatibility.html)。开发机使用 RTX 5060 和驱动 595.95。GTX 1650 属于 sm_75 目标，未直接实测。此路径不支持 Windows x86、核显、Apple GPU 或 Pascal。

| 可选环境变量 | 含义 |
|---|---|
| `MICA_GPU` | 留空或指定 `auto`、`cuda`（别名 `nvidia`）、`cpu`。统一构建下 `cpu` 使用 `SPD2 CPU` 后端；显式请求 `--backend cuda` 而设备不可用时报错。 |
| `MICA_CUDA_DEVICE` | 指定 `--cuda-devices` 列表中的设备序号，与 D3D11 的编号独立。 |
| `MICA_CUDA_CODE=ptx` | 强制使用 PTX，供兼容性自检。默认优先原生模块。 |
| `MICA_CUDA_MEMORY_MIB` | 以 MiB 为单位降低设备缓冲区限额。上限还受剩余显存限制，见[显存预算](GSA1.md)。 |

## 数据流和文件布局

主机解析参数、路径、文件和容器字段，调度设备。归档原文件的 SHA-256 可由主机计算，也可按批次交给 GPU 计算。内容变换、像素预测、rANS 压缩和解压、字节块的 LZ 与差分选择、偏移计算、帧校验、PNG 解压与回放由 GPU 完成。CUDA 故障会中止操作。列出归档目录只需读索引和批次元数据。

| 区域 | 入口 |
|---|---|
| 命令 | [设备和单图命令](../src/frontends/cli/gsc_commands.cpp)与[归档命令](../src/frontends/cli/gsa_commands.cpp) |
| 单图 | [gsc1.cpp](../src/engine/gpu/common/formats/gsc1.cpp) 负责帧布局、检查、编码和解码调度。[png.cpp](../src/engine/gpu/common/formats/png.cpp) 负责 PNG 输入和导出。 |
| 归档 | [gsa1.cpp](../src/engine/gpu/common/formats/gsa1.cpp) 负责目录、批次和归档读写。[gpb1.cpp](../src/engine/gpu/common/formats/gpb1.cpp) 和 [mpr1.cpp](../src/engine/gpu/common/formats/mpr1.cpp) 分别处理内部图片批与原件重建配方。 |
| 共享实现 | [帧布局](../src/engine/gpu/common/runtime/frame_layout.cuh) · [预测](../src/engine/gpu/common/image/) · [字节规则](../src/engine/gpu/common/entropy/) · [原件回放](../src/engine/gpu/common/png/) |
| CUDA 内核 | [驱动](../src/engine/gpu/cuda/runtime/) · [字节编码](../src/engine/gpu/cuda/entropy/) · [图像编码](../src/engine/gpu/cuda/image/) · [PNG](../src/engine/gpu/cuda/png/) |
| 构建和测试 | [内核清单](../src/engine/gpu/cuda/cuda.cmake) · [独立参考解码和回归测试](../tests/cuda/) |

GSC1 按图选择调色板、局部预测或拟合预测。绿色分量先编码，色差和透明度随后处理。独立区域内按 `x + 2y` 顺序交错 32 路 rANS。较小的预测区域能减少每个 warp 的串行工作。拟合区域用图内稀疏样本和两轮加权求解构建定点参数，解码使用整数计算。快速档在大图上仍可启用拟合。区域划分和参数都由帧决定，无外部模型依赖。

[GSA1](GSA1.md) 将文件分批。对适合重建的 PNG，归档保存原始非 IDAT 内容、分块边界、像素帧和 [MPR1 配方](MPR1.md)。已压得很小的文件可能直接进入通用字节批。原样保留的文件、目录和索引全部计入压缩体积。GSA1 没有跨图层和跨图字典引用，单独提取可能仍会读取共享批次。旧 SHPACK1 的跨图优化照常使用。

## 复测

~~~powershell
$env:MICA_GPU = "nvidia"
$env:MICA_BENCH = "$bin\mica-bench.exe"
$env:SHC_CLI = "$bin\shc.exe"
$env:SHPACK_CLI = "$bin\shpack.exe"
python -B tests/cuda/test_archive.py "$bin\shpack.exe" --large
python -B tests/cuda/test_archive_png.py "$bin\shpack.exe" --large
python -B tests/cuda/png_roundtrip.py "$bin\test_cuda.exe" --all
python -B scripts/benchmark-images.py --all --modes speed turbo gsc1 gsc1-fast --warmup --runs 3 --json images.json --csv trials.csv
python -B scripts/benchmark-archive.py --all --jobs 5 --modes cuda cuda-fast --runs 3 --json archive.json
python -B scripts/benchmark-archive.py --all --jobs 5 --modes fast balanced --cpu --json cpu.json
python -B scripts/benchmark_qoi.py --per-group 1 --modes speed gsc1 gsc1-fast --csv cold-start.csv
~~~

输出路径要未被占用。`gsc1-fast` 与 `cuda-fast` 是脚本中的测量标签，命令行统一使用 `--fast`。单图从内存像素开始，包含主机到设备、设备执行、完整帧回传与同步，预先创建 CUDA 上下文。独立进程计时另含启动开销和 PNG 读写。归档计时包含完整目录的实际进程和磁盘操作，打包后重开校验，再对解包文件做独立核对。

## 参考

独立编写并由 OpenAI Codex 辅助实现。研究参考 [DietGPU](https://github.com/facebookresearch/dietgpu) 的 warp 交错熵编码、[TurboWave](https://github.com/shrekoverflow/turbowave) 的图块方案、[LOCO-I](https://www.sfu.ca/~jiel/courses/861/ref/LOCOI.pdf) 的边缘预测、[Gompresso](https://arxiv.org/abs/1606.00519) 的依赖处理、[GDeflate](https://github.com/microsoft/DirectStorage/tree/main/GDeflate) 的分流思路和 [preflate-rs](https://github.com/microsoft/preflate-rs) 的原始压缩器决策修正思路。PNG 读写以 [W3C PNG](https://www.w3.org/TR/png-3/)、[RFC 1950](https://www.rfc-editor.org/rfc/rfc1950) 和 [RFC 1951](https://www.rfc-editor.org/rfc/rfc1951) 为准。
