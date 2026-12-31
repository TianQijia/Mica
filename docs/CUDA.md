# Mica 的 NVIDIA 命令行实验

[Windows 构建](WINDOWS.md) · [基准方法](BENCHMARK.md) · [第三方声明](../THIRD-PARTY.md)

此分支提供 Windows x64 的 `shc.exe` 和 `shpack.exe`。新格式仍在开发中，长期保存请保留原文件和对应版本的阅读器。v1.3.0 稳定包、GUI、旧版 C 解码 SDK 无法读取新格式。普通 SHC、SRA1 和 SHPACK1 仍由原路径读写。

## 构建与设备

在 Windows x64 上准备 Python 3.12 和 [windows-requirements.txt](../scripts/windows-requirements.txt) 中的构建依赖。以下命令在项目根目录执行。

~~~powershell
python scripts/build-windows.py --cuda --arch x64 --benchmark --test
$bin = "$PWD\build\cuda-x64\bin"
& "$bin\shc.exe" --cuda-devices
& "$bin\shpack.exe" --cuda-devices
~~~

可选的 `--cuda` 构建使用 LLVM-MinGW 和 [NVIDIA NVRTC](https://docs.nvidia.com/cuda/archive/12.9.1/nvrtc/index.html)，编译器仅在构建时使用。首次运行由脚本校验并提取 Windows NVRTC 12.9.86；已有安装可设置 `MICA_NVRTC_DIR` 指向含 `nvrtc64_120_0.dll` 和 `nvrtc-builtins64_129.dll` 的目录。程序嵌入 sm_120 的 CUBIN 和 compute_75 的 PTX。需要支持对应机器码或 PTX 8.8 的 NVIDIA 驱动，实测设备为 GeForce RTX 5060、驱动 595.95。其他计算能力 7.5 以上的设备需要实机复核。没有可用 CUDA 设备时，新模式明确失败。

`MICA_GPU` 可留空，或设置为 `nvidia`、`auto`。要指定一张卡，设置 `MICA_CUDA_DEVICE` 为 `--cuda-devices` 中的数字。CUDA 设备序号和旧的 D3D11 序号独立。

## 单图与归档

~~~powershell
& "$bin\shc.exe" pack gsc1 .\input.png .\photo.gsc
& "$bin\shc.exe" info .\photo.gsc
& "$bin\shc.exe" verify .\photo.gsc
& "$bin\shc.exe" unpack .\photo.gsc .\recovered.png

& "$bin\shpack.exe" pack --cuda --jobs 5 .\backup.gsa .\folder
& "$bin\shpack.exe" info .\backup.gsa
& "$bin\shpack.exe" list .\backup.gsa
& "$bin\shpack.exe" verify --jobs 5 .\backup.gsa
& "$bin\shpack.exe" unpack --jobs 5 .\backup.gsa .\recovered
~~~

每个输出使用尚不存在的路径。按文件头识别新格式。

- **GSC1** 保留解码后的尺寸和所有直通 RGB 或 RGBA 样本，含透明像素的隐藏颜色。输入支持静态 PNG 的 8 位、低位深灰度和索引色、tRNS 与 Adam7。高位深和动画会报错。输出使用无压缩的 DEFLATE 块写入标准 PNG，可能比原图大。需要保留元数据、原始 PNG 压缩方式与所有文件字节时使用 GSA1。
- **GSA1** 在完整归档或选取路径时验证所需文件的 SHA-256。保留文件名、相对路径、空目录和 Windows 只读属性。新建时跳过 .DS_Store，目录规则沿用 SHPACK1。使用 `--jobs 1` 至 `--jobs 8` 控制主机侧文件工作。不会覆盖已存在的目标。当前未提供跨图优化、GUI 预览或 CPU 版的新格式阅读器。
- **主机与设备分工**　主机负责路径、文件 I/O、容器字段、设备调度、内存预算和独立的文件完整性核对。设备完成 GSC1 变换、模型、熵编码与解码、紧凑排列和 CRC，原始字节模式可选择 LZ、周期、整数差分或原样块。PNG 入口的 DEFLATE、去滤波、调色板、隔行恢复以及 PNG 写出也由内核完成。旧格式的 `gpu`、`gpufit` 和 `--gpu-zstd` 保持原有语义。

### [GSA1 归档格式](GSA1.md)与 PNG 原件

GSA1 可以将一批 PNG 的 IDAT 交给 CUDA 解码，先比较像素帧和最低还原开销，再为可能节省体积的候选生成 [MPR1 逐字节配方](MPR1.md)。配方记录原始 DEFLATE 树头、行滤镜、匹配决策差异及尾部填充。归档保留 PNG 的非 IDAT 内容与原分块边界。逐个文件计入全部成本，节省空间时才替换原件。隔行图、不能可靠重建的输入和没有收益的候选可按原文件保存。归档读取时重建的结果必须通过原文件 SHA-256。

## 验证与计时

~~~powershell
$env:MICA_GPU = "nvidia"
$env:MICA_BENCH = "$bin\mica-bench.exe"
$env:SHC_CLI = "$bin\shc.exe"
$env:SHPACK_CLI = "$bin\shpack.exe"
python -B tests/cuda/reference.py "$bin\test_cuda.exe"
python -B tests/cuda/test_archive.py "$bin\shpack.exe" --large
python -B tests/cuda/test_archive_png.py "$bin\shpack.exe" --large
python -B tests/cuda/png_roundtrip.py "$bin\test_cuda.exe" --all
python -B scripts/benchmark-images.py --all --modes speed fusion turbo gsc1 --json images.json --csv trials.csv
python -B scripts/benchmark-archive.py --all --jobs 5 --modes fast balanced cuda --json archive.json
python -B scripts/benchmark_qoi.py --per-group 1 --modes speed gsc1 --csv cold-start.csv
~~~

QOI 官方数据包的路径、输入筛选与校验方式见[基准方法](BENCHMARK.md)。输出文件名必须未被占用。单图对照从内存像素开始，包含主机到显卡、设备执行、完整数据流、回传和同步。首个上下文初始化在计时前完成。每图由主机逐字节核对。独立进程 CLI 测量另计初始化和文件读写。归档按完整目录测量进程时间与实际归档字节数，另做原文件复验。

## 实现与参考

[编译与入口](../src/engine/gpu/cuda/cuda.cmake) · [帧格式](../src/engine/gpu/cuda/formats/gsc1.hpp) · [通用熵核](../src/engine/gpu/cuda/entropy/byte_rans.cu) · [预测器](../src/engine/gpu/cuda/image/wavefront_rans.cu) · [归档](../src/engine/gpu/cuda/formats/gsa1.cpp)

独立编写并由 OpenAI Codex 辅助实现。研究参考 [DietGPU](https://github.com/facebookresearch/dietgpu) 的 warp 交错熵编码、[TurboWave](https://github.com/shrekoverflow/turbowave) 的图块方案、[LOCO-I](https://www.sfu.ca/~jiel/courses/861/ref/LOCOI.pdf) 的边缘预测、[Gompresso](https://arxiv.org/abs/1606.00519) 的依赖处理、[GDeflate](https://github.com/microsoft/DirectStorage/tree/main/GDeflate) 的分流思路和 [preflate-rs](https://github.com/microsoft/preflate-rs) 的原始压缩器决策修正思路。PNG 读写以 [W3C PNG](https://www.w3.org/TR/png-3/)、[RFC 1950](https://www.rfc-editor.org/rfc/rfc1950) 和 [RFC 1951](https://www.rfc-editor.org/rfc/rfc1951) 为准。
