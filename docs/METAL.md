# Mica · Apple silicon Metal Backend

[English](#english) · [Mica CLI](MICA-CLI.md) · [Windows & Linux CUDA](CUDA.md) · [构建](BUILD.md) · [GSA1](GSA1.md) · [MPR1](MPR1.md) · [互读样本](../tests/cuda/INTEROP.md)

在 Apple 芯片 Mac 上，统一桌面应用 `Mica.app`、统一命令行 `mica` 以及兼容命令行 `shc` / `shpack` 均内置 `GSC1` / `GSA1` 的 Metal 后端（并包含 `SPD2 CPU` 回退后端）。第一代兼容应用（Studio / Archive）和 SHC C 解码 SDK 仍沿用原有的 SHC / SHPACK1 格式。

## 选择保存内容

默认单图 GSC 复用 GSA1 的 GPU PNG 原件重建，逐字节还原原 PNG（包括压缩信息、调色板、元数据和 SHA-256）。不适合配方的图像按原件字节保存；原件校验不等于源 PNG 像素一定可解码（可用 `--pixels` 严格验证）。详见 [SRC1](GSC1-SOURCE.md)。显式选择 `--pixels` 时，旧像素模式保存静态 PNG 的直通 RGB8 或 RGBA8，含 alpha 为零时的隐藏颜色。支持低位深灰度和索引、tRNS 及 Adam7。16 位或动画 PNG 会报错。输入和重建的 PNG 各限 512 MiB。导出的 PNG 使用 GPU 自适应行滤波和主机 zlib 快速压缩，尺寸、像素和通道保持一致，兼容的元数据按原始块保留，PNG 压缩方式会变化；不能安全重写的附加块会报错，应改用 GSA 保存原件。详见 [GSC PNG 元数据](GSC1-METADATA.md)。

```sh
build/bin/shc pack gsc1 input.png image.gsc
build/bin/shc pack gsc1 --fast input.png quick.gsc
build/bin/shc verify image.gsc
build/bin/shc unpack image.gsc restored.png
```

批量处理可复用一个 Metal 上下文和工作缓冲。它递归处理对应扩展名、保留包含图片的相对目录、生成独立帧，并以有界预取和异步写入交叠 CPU I/O；大缓冲同步处理。目标目录必须不存在，失败不发布部分结果。

```sh
build/bin/shc pack gsc1 --batch pictures frames
build/bin/shc pack gsc1 --fast --batch pictures quick-frames
build/bin/shc unpack --batch frames restored
```

要保留 PNG 本身或归档目录，用 `shpack`。单一目录收录其内容，保留相对路径、空目录、只读属性和文件字节。跳过 `.DS_Store`，不保存时间戳、ACL 和扩展属性。会拒绝 Windows 保留名、路径冲突以及当前卷上会重名的条目。输出文件和解包目录必须尚不存在。

```sh
build/bin/shpack pack --metal --jobs 5 originals.gsa pictures
build/bin/shpack pack --metal --fast --jobs 5 quick.gsa pictures
build/bin/shpack info originals.gsa
build/bin/shpack verify originals.gsa
build/bin/shpack unpack originals.gsa restored
build/bin/shpack unpack originals.gsa selected subfolder/photo.png
```

两个平台均按帧头识别默认和快速档。Windows x64 的 NVIDIA 预览版创建归档时用 `--cuda`，单图命令及两种格式的读取命令相同。解包无需指定写入设备或档位。两端可选择不同的图内拟合系数、原件存储方式和批次，互读以还原内容为准。

## 执行分工

- [公共前端](../src/frontends/cli/gsc_commands.cpp)识别命令和签名，旧 SHC、SRA1、SHPACK1 仍交给各自的原读写路径。GSC1、GSA1、GPB1、MPR1 与 PNG 的布局、界限检查和调度在 [gpu/common/formats](../src/engine/gpu/common/formats/)。
- 两种后端共享[波前遍历和概率归一化](../src/engine/gpu/common/image/wavefront.cuh)、[预测残差 rANS](../src/engine/gpu/common/entropy/predictive_rans.cuh)、[预测特征](../src/engine/gpu/common/image/prediction.cuh)、[调色板](../src/engine/gpu/common/image/palette.cuh)、[字节编码规则](../src/engine/gpu/common/entropy/bytes.cuh)、[匹配预测](../src/engine/gpu/common/png/forecast.cuh)及[配方记录和回放](../src/engine/gpu/common/png/recipe.cuh)。解码使用帧内的量化系数和整数运算。
- [Metal 驱动](../src/engine/gpu/metal/runtime/driver.mm)在本机编译程序内嵌的 MSL，使用统一内存和 32 路 SIMD 组。对适用的图像，GPU 先判断颜色数，再通过间接调度选择索引或预测编码。归档的 PNG 像素可直接交给帧编解码器。内存视图只在命令完成后交给调用方。
- GPU 执行变换、拟合、熵编码与解码、GSC1 双 CRC、PNG 过滤与逆过滤、DEFLATE 处理、Adler 校验和 PNG 原件组装。主机处理 I/O、路径、目录、容器边界、调度、单图导出 PNG 的 zlib 压缩。归档原件的 SHA-256 可由主机计算，也可按批次交给 GPU 计算。打包完成后重新打开归档逐项校验。归档可直接保留低收益的原件。GPU 失败会中止内容操作。

运行要求是 macOS 26+、Apple 芯片和支持二级参数缓冲及 `MTLGPUFamilyApple7` 的 Metal 设备。可通过 `--backend auto|cpu|metal`（或环境变量 `MICA_GPU`）选择后端：显式指定 `--backend cpu`（或 `MICA_GPU=cpu`）时使用多线程 `SPD2 CPU` 编解码 `GSC1` 和 `GSA1`；`auto` 优先选用 Metal，无兼容设备时回退到 `SPD2 CPU`。归档目录的 `inspect` / `info` 和 `list` 无需初始化 GPU。

设备缓冲预算取物理内存和 Metal 建议工作集两者较小值的一半。用进程环境变量 `MICA_METAL_MEMORY_MIB` 指定正整数可进一步调低。大包可在读取时按整张图片拆批，并按需使用有界的匹配窗口。若单项仍无法容纳，操作失败并清理暂存输出。CLI 的缓冲峰值只统计该设备上下文持有的工作缓冲，进程 RSS 另计。

## 构建与测试

按[构建指南](BUILD.md)准备依赖。在仓库根目录运行以下命令。完整测试使用现有的 `build/benchmarks/qoi_benchmark_suite.tar`，还会验证超过 4 GiB 的逻辑文件和跨内存预算的 PNG 重建。

```sh
make build
make test-metal
./scripts/macos/test-metal.sh --large
```

[双向互读测试](../tests/cuda/test_interop.py)默认生成合成用例，附加[两个真机 ZIP](../tests/cuda/INTEROP.md) 可直接验证 Apple M4 与 RTX 5060 交换的 10 个图像帧和两个归档。另有独立的 Python 参考实现，能在测试中检查字节帧及预测图像的还原结果。

## 复测

[Apple M4 全量报告](../benchmark/2026-12-31-macos-m4-metal/README.zh-CN.md) · [RTX 5060 原始报告](../benchmark/2026-12-31-windows-x64-cuda/) · [双端对照 CSV](../benchmark/2026-12-31-macos-m4-metal/comparison.csv)

请为每次运行选择新的输出文件。四档轮换时，每张先预热一次，再各测三次，取每张图各方向的中位数，再对所有图片等权平均。单进程从内存像素开始，包含提交、主机与设备之间的数据交接、帧校验和同步。逐次启动计入进程初始化及 PNG 读写。原件归档计入文件 I/O、目录、哈希与打包后复验。完整归档另做独立的文件清单比对。

```sh
make benchmark-tools
MICA_GPU=metal python3 -B scripts/benchmark-images.py --all --warmup --runs 3 \
  --modes speed turbo gsc1 gsc1-fast --csv images.csv --json images.json
MICA_GPU=metal python3 -B scripts/benchmark_qoi.py --per-group 1 \
  --modes speed gsc1 gsc1-fast --csv startup.csv
MICA_GPU=cpu python3 -B scripts/benchmark-archive.py --all --cpu --jobs 5 \
  --modes fast balanced --runs 1 --json cpu.json
MICA_GPU=metal python3 -B scripts/benchmark-archive.py --all --jobs 5 \
  --modes metal metal-fast --runs 3 --json gpu.json
```

## English

[Apple M4 results](../benchmark/2026-12-31-macos-m4-metal/) · [Paired Metal and CUDA data](../benchmark/2026-12-31-macos-m4-metal/comparison.csv)

Build the standalone macOS 26+ CLI with `make build` on Apple silicon. Run `make test-metal` for native round trips, independent reference checks and interchange tests. The extended run also checks the full local QOI corpus, large files and constrained device memory.

Default `shc pack gsc1 [--fast] INPUT.png OUT.gsc` preserves PNG source bytes through GPU recipe replay or exact byte storage; see [SRC1](GSC1-SOURCE.md). Select `--pixels` for straight RGB or RGBA samples, including hidden colours at alpha zero. Use `shpack pack --metal [--fast] OUT.gsa PATH...` for byte-exact originals with relative paths. The [Windows NVIDIA CLI](CUDA-CLI.md#english) uses `--cuda` when creating archives. Each platform can verify and unpack either writer's files with the same commands. The GPU performs content coding, frame checksums, PNG replay and standalone PNG adaptive row filtering; zlib compresses the standalone PNG output on the host. Archive SHA-256 checks can run on the host or in batches on the GPU. A device failure aborts the operation. Existing SHC and SHPACK1 files keep their original readers.


Batch CLI: `shc pack gsc1 [--fast] --batch INPUTDIR NEWDIR` and `shc unpack --batch INPUTDIR NEWDIR`. Process supported extensions recursively, preserve the relative paths of images, group original PNG members for GPU recipe processing, reuse one GPU context, and keep each frame independently decodable. The target must not exist; failures do not publish a partial directory. Large host buffers run synchronously to limit overlap memory.

For host-only batch regression tests without a GPU, run `bash tests/cuda/test_batch_host.sh`. On Linux it also builds the real routing code with a test-only fake codec to exercise publication and failure paths. It does not emulate GPU kernels or measure device performance.



Native TIFF support uses the shared [TIF1 exact source contract](GSC1-SOURCE.md#tif1--exact-classic-tiff-gpu-reconstruction) and existing Metal span-copy and GPU raster kernels. Unsupported or unprofitable TIFF sources retain their exact opaque/ordinary source path.
