# Mica 第三次提交的本机验证

精确提交 `9a5632bc182faef3f3e8b80c3197300a6cc70223`，树 `3eafda682acffe0234f8c4f2f3ada6181a05c1f8`，父提交 `7e22e2ca81caa354c8632d9d08c307265f115f5f`。独立工作树 `Mica-9a5632b-check`，分离 HEAD，源码、索引和未跟踪文件均无变更。正式构建和下列补充检查按顺序执行。汇总 JSON 保存测试项、可执行文件与原始日志的 SHA-256。

## 构建和原生测试

| 构建 | 通过 | 跳过 | 失败 | 套件用时 s | 日志 |
|---|---:|---:|---:|---:|---|
| Windows CPU | 33 | 1 | 0 | 110.10 | 构建 · 完整 CTest |
| Windows CUDA | 49 | 1 | 0 | 186.14 | 构建 · 完整 CTest |
| Ubuntu WSL2 CPU | 13 | 0 | 0 | 12.26 | 构建 · 完整 CTest |
| Ubuntu WSL2 CUDA | 32 | 0 | 0 | 136.91 | 构建 · 完整 CTest |

127 项通过，0 项失败。Windows 两个配置均缺少 AMD 设备，仅跳过 `d3d11_amd`。两处先前失败的 Windows 测试链接和 `shpack --devices` 旧设备清单现已通过。时间是 CTest 墙钟时间，不能当作编解码性能。

两端使用同一台 Core Ultra 7 265、GeForce RTX 5060、PCI 0x2D0510DE、驱动 595.95、CUDA Driver API 13.2、计算能力 12.0，nvidia-smi 报告显存 8,151 MiB。Windows 11 10.0.26200，LLVM MinGW Clang 23.1.8、CMake 3.31.10。Ubuntu 24.04.4 LTS 为 WSL2 原生 x86-64 ELF，GCC 13.3.0、glibc 2.39、CMake 3.28.3，普通用户执行。未测试裸机 Linux、其他显卡或旧驱动。Windows 环境 和 Linux 环境 含 Release 编译参数与测试开关。

## 四份本地构建物

| 构建 | 文件 | 字节 | SHA-256 |
|---|---|---:|---|
| Windows CPU | Mica-1.3.0-Windows-x64.zip | 15,096,835 | `7e57e7181b0ceb7fb8111b75f079dc7da5ef93d9ddf1a4ab8dd050c9812625cc` |
| Windows CUDA | Mica-GPU2-Preview-Windows-x64-CLI.zip | 12,321,360 | `892eda8042dd1be8d18c36503ea65a39b9447d13160c7b3dbe0325c4bdc8db8c` |
| Ubuntu WSL2 CPU | Mica-1.3.0-Linux-x64-CPU-CLI.tar.gz | 8,284,250 | `bacbdaeac9d8f960bf53bff43c55054409fceb856ef638b2e17d6a82f5629d10` |
| Ubuntu WSL2 CUDA | Mica-1.3.0-Linux-x64-CUDA-CLI.tar.gz | 12,628,747 | `87073f1bdba5ff223c847b8cda145554a32ca6b69e5c67f9f02a7bd55c59c87e` |

仅供验证，未发布。对压缩包内 `shc` 和 `shpack` 逐字节核对构建文件，并直接运行提取出的 CLI。Windows 导入表 与 Linux 动态依赖、版本和模块 可复核。CUDA 版本内嵌 compute_75 PTX 和 SM 75、80、86、89、90、100、120 七份 CUBIN。两个平台两个程序均通过默认 sm_120 和强制 PTX 加 256 MiB 设备缓冲预算自检。运行无需链接 CUDA Toolkit、NVRTC 或 CUDA runtime，启用 CUDA 需本机 NVIDIA 驱动。CPU 构建不含该驱动加载器，Windows 的旧功能仍引用 D3D11 和 DXGI。Ubuntu 依赖系统 libcrypto.so.3、libstdc++ 等，shpack 另需 ICU 74。

## 后端、故障与字节核对

| 系统 | 选择与环境变量检查 | 正常 | 预期拒绝 | 策略检查 | 调度命令 / 统计行 | 向量化 |
|---|---:|---:|---:|---:|---:|---|
| Windows | 190 | 109 | 81 | 42 | 74 / 94 | SIMD |
| WSL2 | 212 | 123 | 89 | 42 | 74 / 94 | SIMD |

- 实测 `auto`、`cpu`、`cuda`、`nvidia`、大小写、CLI 优先、环境变量冲突、错误后端、隐藏设备和无效序号。CPU 模式 5 确实拟合。单图探针一轮拟合采样 5,694 个，559 个系数非零。该探针 CPU 设备缓冲 0，CUDA 设备缓冲峰值 2,752,512 B，仅指这张合成图的编解码器分配。
- 两端使用真实驱动并同时指定 `MICA_CUDA_CODE=ptx`、`CUDA_DISABLE_PTX_JIT=1`、`CUDA_CACHE_DISABLE=1`。枚举成功后加载 PTX 返回 223。自动模式下图像和归档均转 CPU 并还原成功，显式 CUDA 返回 1 且没有新文件。无效环境配置直接报错。官方 policy 测试只使用测试回调，另有独立同进程探针链接同配置的生产库和资源。
- 40 次损坏 GSC/GSA 的 CLI verify 与 unpack 拒绝符合预期，未发布损坏内容。独立探针在校验错误后保持原后端和作业数，同一实例随后正确解出有效帧。
- WSL2 加载器隔离 使用 `ld-linux-x86-64.so.2 --inhibit-cache` 并清除 `LD_LIBRARY_PATH`，实际动态加载报 `libcuda.so.1` 不可用。两种包共 32 项操作，自动 CPU 的单图和归档打包、校验、还原、目标保护、批量目录保护均通过。此机器安装了驱动，隔离检查与云端无驱动主机结果分开。外部检查脚本初次把原件路径的 `GPB1-CPU` 误写为像素路径的 `SPD2 CPU`，按源码核实后更正断言并补查 GSC1/GSA1 文件头。程序无改动。
- POSIX 实测受限目录权限回滚、规范化文件名冲突与错误索引拒绝、根符号链接和末尾分隔符处理。混合 PNG、BMP、两种字节序 TIFF、JPEG 和普通数据，打包后比较相对路径和逐文件 SHA-256。作业数 1 至 8 均满足外层加内层减一等于实际预算，未超过请求数。
- AUTO 的两个构建、独立 SCALAR 和 NATIVE 每项比较 962,460 个直接向量和 100,000 个实际特征向量。三个模式 5 帧在各配置、Windows 与 Linux 间 SHA-256 一致。

## 跨端互读与复现

[8 组复验](interop-8.csv)使用第三版的四个读端，复用原 C 的 7 份冻结 ZIP，读取前重新比较 SHA-256。每组 14 个像素帧、22 个原件、2 个归档，总计 112、176、16。像素对比直通 RGB/A，原件检查字节与相对路径。另测独立旧模式向量、错误数据、旧 SPD1 和 SHPACK1。完整 28 组原始矩阵 属于 `7e22e2c`。

按协调要求不重复全量 QOI、matched13 或 mixed55。唯一速度依据来自同一机器的 7e22e2c 计时、压缩体积、峰值与局限。13 张图的默认 CUDA 热态编码与解码合计 Windows 为 15.301 / 14.959 ms，WSL2 为 16.695 / 15.018 ms。均不代表本次提交或端到端性能。

在此工作树根目录使用四份本机命令记录 Windows CPU、Windows CUDA、WSL2 CPU、WSL2 CUDA。Windows 补充脚本 和 WSL2 补充脚本 需要已构建目录、同一 Python 和固定样包。所有检查程序与进度快照均在工作树外，不提交到项目。

两轮结束后清除了可重建的编译目录、重复工具和临时解包副本。四份已验证压缩包和校验清单保留在此工作树的 dist。WSL2 原生程序保留在 ~/.local/share/mica-9a5632b-verify/dist/{cpu,cuda}/bin/。构建命令记录了当时的路径，补充探针复现需先准备相同构建目录。详见第四版定向验证和清理清单。
