# Mica 里程碑 B · Linux x86-64 CUDA

2027-01-01 UTC · [正式提交 81e9dbf](https://github.com/TianQijia/Mica/commit/81e9dbf23bd279950ad8452a4f3d7edd6e23966a) · 可恢复快照 · 各阶段记录

工作树 `WORKSPACE/Mica-Linux-CUDA`。从 `origin/main` 的 `130cca36f2f8e851e22aebe9e4c71d10530f3328` 单独创建。正常推送后从远端核对 `feature/cross-platform-codec` 为 `81e9dbf23bd279950ad8452a4f3d7edd6e23966a`，当时只有一个新增提交。未创建 PR、未合并。后续若协作分支推进，请用该提交复现实验。

## 交接

- 从仓库执行 `git fetch origin feature/cross-platform-codec`。以 B 提交为后续合并基础。避免丢弃其他开发组的改动。
- `Context ctx` 载入驱动及枚举。调用 `ctx.findDevice()`，以返回的序号读取 `ctx.cards[i]`。负数表示没有符合架构及 `MICA_CUDA_DEVICE` 条件的设备。缺失驱动、初始化异常或无可见设备抛出 `mica::gsc::Error`。此时尚未调用 `cuCtxCreate` 或加载内核。探测成功不保证后续模块加载和显存分配成功。
- 若主选择器已经确定设备，在包含 CUDA 驱动头的目标上一致定义 `MICA_GSC_DEVICE`，旧 `MICA_GPU` 检查会让出选择权。独立版本保留原开关。新增的物理设备探测测试覆盖环境值冲突。CPU 编解码及 auto 回退仍归后续小组。
- `scripts/build_deps.py` 共用 Windows 固定依赖和校验。CUDA 编译期从固定 Linux 或 Windows NVRTC 12.9.86 生成七个 CUBIN 和 compute_75 PTX，可指定 `MICA_NVRTC_DIR`。Linux ELF 通过只读段加载模块，运行时按需打开 `libcuda.so.1`。没有修改内核算法、GSC1/GSA1 布局、SPD2 或公共后端选择器。
- Linux 一代单图使用内置 PNG、JPEG、JXL、WebP 和未压缩 BMP 读取器，不含 Windows WIC、Apple ImageIO 或旧 GPU 训练。已验证旧 SHC 与 SHPACK1 的跨平台读取。二代原件存档独立识别来源类型。初步安装位置是 `<prefix>/bin` 和 `<prefix>/share/doc/mica`，正式分发、CI 和文档由后续组接手。
- 改动共 26 个文件，见按文件列出的变更。工作树未包含其他验证工作区，代码快照在仓库外。可用 `git show 81e9dbf` 复核。

## 真机验证

环境为 Ubuntu 24.04.4 LTS，WSL2 6.18.40.1，GCC 13.3、glibc 2.39，Windows x64 和 Linux 共用设备 0 NVIDIA GeForce RTX 5060，PCI 0x2D0510DE，计算能力 12.0，驱动 595.95，Driver API 13.2。Ubuntu 端直接执行 ELF。没有裸机 Linux 或 macOS 硬件实测。未使用 CPU 模拟作为 GPU 证据。

| 项目 | 结果 | 证据 |
|---|---|---|
| Ubuntu CUDA 开启物理设备测试 | 22/22 | CTest · 构建 |
| Ubuntu CUDA 仅主机测试 | 5/5 | CTest |
| Ubuntu 无 CUDA 旧版 CLI | 3/3 | CTest |
| Windows x64 CUDA | 42 通过，D3D11 AMD 设备缺失跳过 1，失败 0 | CTest · 构建与打包 |
| 驱动及分发 | 两个程序均通过 sm_120 和强制 PTX 256 MiB。排除 WSL 库缓存后驱动不可加载，版本命令可用而 CUDA 自检明确失败。无可见设备、无效序号、错误代码和预算均报错 | file、ldd、readelf、设备记录 · 模块散列 · 解包验证 |
| Windows ↔ WSL2 | 每个方向每档 52 个单图和 55 个归档文件按字节恢复。两个写入端的 104 个 GSC、2 个 GSA、一个 SHC 和一个 SHPACK1 均逐字节相同 | Windows 解码 · Linux 解码 · 双方散列 |

## 相同输入，分别列出耗时

混合输入共 55 个文件，46,922,087 字节。清单 SHA-256 为 `80d121725b7a41b7318a5caaa21a0411a4bbbd3d9ae6eba6e5621061577087cf`。4 个作业，设备缓冲上限 1,024 MiB。以下各列为 3 轮实际秒数的中位数。打包包含内部复验，单独 verify 不计入解包。两端每轮均核对原件。

| 运行环境 | 档位 | 归档字节 | 打包 s | 另行校验 s | 解包 s |
|---|---|---:|---:|---:|---:|
| Linux WSL2 | 默认 | 14,607,504 | 0.4194 | 0.2687 | 0.2834 |
| Linux WSL2 | 快速 | 15,443,437 | 0.3500 | 0.2573 | 0.2648 |
| Windows | 默认 | 14,607,504 | 0.8212 | 0.6133 | 0.6620 |
| Windows | 快速 | 15,443,437 | 0.3222 | 0.1826 | 0.2208 |

Windows 默认三轮打包为 1.0634、0.8212、0.3832 秒，解包为 0.6620、0.7196、0.2525 秒。波动明显，无法据此判断系统间速度优劣。Linux 原始记录 · Windows 原始记录 · 原件清单

单图基准按 QOI 每组 1 张，共 13 张，预热后 3 轮。每张取中位数再对图片求平均，包含设备传输和同步。三组 78 条逐轮记录的文件标识、尺寸和像素误差均匹配。13 张清单 SHA-256 为 `765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`。按约定没有重跑完整 QOI。

| 环境 | 默认 编码 / 解码 ms | 快速 编码 / 解码 ms |
|---|---:|---:|
| Windows 原始 main | 1.2793 / 1.1638 | 1.2005 / 0.8856 |
| Windows B | 1.2028 / 1.1795 | 1.1065 / 0.8599 |
| Linux WSL2 B | 1.1978 / 1.0696 | 1.0985 / 0.8589 |

## 复现

Ubuntu 24.04，Python 3.12。此次工具链用用户目录下的 Ubuntu 包以独立 sysroot 运行。普通开发机可安装相同依赖。测试产物和工具链已清理，原有 QOI 数据保持不变。下列命令从仓库根目录执行。

~~~bash
sudo apt-get install build-essential cmake ninja-build nasm curl ca-certificates pkg-config libssl-dev libicu-dev python3 python3-pil
python3 -B scripts/build-linux.py --test -j 8
python3 -B scripts/build-linux.py --cuda --test --benchmark -j 9
python3 -B scripts/build-linux.py --cuda --gpu-tests --benchmark --install-prefix "$PWD/dist/linux-stage" -j 9
B=build/linux-cuda-x64
export MICA_GPU=nvidia
"$B/bin/shc" --cuda-devices
"$B/bin/shc" --cuda-check
MICA_CUDA_CODE=ptx MICA_CUDA_MEMORY_MIB=256 "$B/bin/shpack" --cuda-check
ldd dist/linux-stage/bin/shpack
# QOI 指向官方 qoi_benchmark_suite.tar。corpus 和输出文件须为新路径。
python3 -B scripts/benchmark-images.py "$QOI" --worker "$B/bin/mica-bench" --per-group 1 --modes gsc1 gsc1-fast --warmup --runs 3 --csv linux-13.csv --json linux-13.json
python3 -B scripts/benchmark-mixed-gpu.py "$QOI" corpus --shpack "$B/bin/shpack" --count 16 --jobs 4 --budget-mib 1024 --runs 3 --expect-manifest 80d121725b7a41b7318a5caaa21a0411a4bbbd3d9ae6eba6e5621061577087cf --out linux-mixed.json
~~~

Windows 在配有项目依赖的 Python 3.12 环境执行 `python -B scripts/build-windows.py --arch x64 --cuda --benchmark --test --package --jobs 8`。同一批样本复用已核对的 manifest，Windows 命令加 `--reuse` 并将路径替换为 `build/cuda-x64/bin` 的可执行程序。双向测试辅助脚本为 cross_read.py。

本地 Linux 测试包 · Windows 回归包。Linux 测试包在安装目录额外附带各固定库声明及 SHA256SUMS。它们未经发布，其他 SM 架构、驱动版本、独立裸机、完整性能目标和 CPU 组的最终选择器尚未验证。
