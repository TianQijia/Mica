# Mica 第四次提交的定向验证

**12 项定向 CTest、4 个跨系统读取方向、2 个 Linux 安装包自检全部通过。** 两个错误打包模式均按预期拒绝，没有发布错标文件。未发现需要补丁的回归。

- 提交 `7622c42477b841d2f9a787d6fb98a1dc44347e14`，树 `3dd38cc722c2cc2e5e5ede7d84f0e90c31e0d283`，父提交 `9a5632bc182faef3f3e8b80c3197300a6cc70223`。
- 通过 origin 的 `feature/cross-platform-codec` 核对版本。分离工作树 `Mica-7622c42-check` 保持干净，没有改动生产代码或提交、推送、创建 PR、合并。
- 只复用上版固定依赖的源码、静态库、头文件和工具链。当前工作树重新生成 CMake 配置，构建两个 CLI、策略测试、CUDA 模块和嵌入资源。Release，Ninja，构建并行度 10，测试串行。关闭 GUI 和 benchmark。
- 同一台 Core Ultra 7 265、RTX 5060、驱动 595.95、PCI 0x2D0510DE、SM 120。Windows 11 10.0.26200 使用 Clang 23.1.8。Windows 参数。Ubuntu 24.04.4 LTS 使用 GCC 13.3、glibc 2.39 和 WSL2 的真实 RTX 通道。Linux 参数。覆盖原生 ELF，未测裸机 Linux、其他 GPU 或旧驱动。云端实机无驱动与 Mac 结果不计入本机数据。

## 测试范围

| 构建 | 通过 | 定向项目 | 复现命令与日志 |
|---|---|---|---|
| Windows CPU | 2/2 | backend_policy、cli | 构建 · 测试 · 输出 · 完整 CTest |
| Windows CUDA | 3/3 | backend_policy、cpu_cuda、cuda_cpu_ordinary | 构建 · 测试 · 输出 · 完整 CTest |
| WSL2 CPU | 3/3 | backend_policy、cli、linux_cli | 构建 · 测试 · 输出 · 完整 CTest |
| WSL2 CUDA | 4/4 | backend_policy、cpu_cuda、cuda_cpu_ordinary、linux_cli | 构建 · 测试 · 输出 · 完整 CTest |

每套都运行到小 PNG 转 STORE 后的回读回归。CUDA 构建中，官方 `spd2_cpu_cuda` 分别验证两个方向各 10 帧和 2 个归档。另检查 `--backend` 优先级、`MICA_GPU=nvidia` 别名、自动模式、显式不可用错误、Windows 旧 `--devices`、SPD1 和 SHPACK1。Windows 两种构建与 Linux 两种安装包均执行第一代兼容检查。

## 作业上限与原件

32 条调度记录 逐行验证 `pipeline_jobs + codec_jobs - 1 = job_budget`。外层与内层共用调用线程。下表为计划作业数，不表示同时忙碌的线程数量。

| 路径 | 请求 4 时的外层 / 内层 | 请求 8 时的外层 / 内层 |
|---|---|---|
| CPU 且有图像任务 | 2 / 3 | 4 / 5 |
| CPU 仅复核或还原 STORE + Zstd | 4 / 1 | 8 / 1 |
| CUDA 图像 | 4 / 1 | 8 / 1 |

1×1 PNG 在尝试编码后按 `CPU-STORE` 存放，文本为 `CPU-ZSTD`。首次打包要评估图片，所以 CPU 仍可预留图像作业。包内复核、独立校验与解包都没有重复预留闲置的内层作业。4 是本次回归用例传入的预算，8 作业也通过。图像混合测试用 4 作业写、8 作业读。

[独立样本的四条记录](interop-4.csv) 同时验证 GSC 原件、含 PNG 与文本的 GSA、索引 SHA-256、还原后的相对路径与文件内容。每个读端从另一系统、另一后端读取。两系统上相同后端产生的这组 GSC 和 GSA 均逐字节相同。CPU 与 CUDA 产物允许码流不同。

| 写入端 | 读取端 | PNG 原件 SHA-256 | 归档成员 SHA-256 |
|---|---|---|---|
| WSL2 CUDA | Windows CPU | 一致 | 2/2 |
| WSL2 CPU | Windows CUDA | 一致 | 2/2 |
| Windows CUDA | WSL2 CPU | 一致 | 2/2 |
| Windows CPU | WSL2 CUDA | 一致 | 2/2 |

PNG 的 SHA-256 为 `709e1ed5ef8c5209907cb91a326554adc63ec9f4d23b903fc2e98da3c12c6ba2`。文本为 `8f95a532fa2450ff3e9964f94944d5b32020d178ebd3fabddfff68241396ada7`。详见 Windows 写入、WSL2 写入、Windows 读取、WSL2 读取。

## 可运行文件与包验证

Windows 留存实际测试过的 CPU CLI 和 CUDA CLI，各含 `shc.exe`、`shpack.exe` 与 `SHA256SUMS.txt`。本轮没有生成新的 Windows 发布安装包。Linux 另保留 WSL2 的 `~/.local/share/mica-7622c42-verify/dist/{cpu,cuda}/bin/`。

| 构建 | 本地安装包 | 字节 | SHA-256 |
|---|---|---:|---|
| WSL2 CPU | Mica-1.3.0-Linux-x64-CPU-CLI.tar.gz | 8,284,796 | `e8a38bd7703eef34f4d7a04dc9b83730c66cc472e6ff656f7111b3b8d9c11ae8` |
| WSL2 CUDA | Mica-1.3.0-Linux-x64-CUDA-CLI.tar.gz | 12,629,668 | `d072ab10ded330326a4bdae28392b590c84f65a494f4956fabc94cf17677d5f7` |

- 打包命令 对 Linux 两个 CLI 分别检查模式、ELF 依赖、归档前后内容。CUDA 标为 CPU 时，能力清单不符合目标而失败。CPU 标为 CUDA 时，缺少嵌入 PTX 而失败。错标 CPU 和 错标 CUDA 都未产生包。
- Windows PE 和 Linux ELF 无 CUDA Toolkit、NVRTC 或驱动的直接链接。CUDA 版的 compute_75 PTX、7 份 CUBIN 与模块文件逐字节核对。默认 `--cuda-check` 真实加载 sm_120。CPU 构建不含 CUDA 加载器。Windows 保留旧平台 API，Linux 使用系统 libcrypto、libstdc++ 与 ICU 74 等。
- 驱动隔离结果 使用系统 `ld-linux-x86-64.so.2 --inhibit-cache` 启动提取出的原始 ELF，清除 `LD_LIBRARY_PATH`。本机装有驱动，禁用加载器缓存后 CUDA 构建明确报告 `libcuda.so.1` 找不到，自动选择 CPU，显式 CUDA 拒绝。未改系统驱动或 GPU。两个包均运行仓库 selftest，每包通过 14 个像素帧、22 个原件、2 个归档，以及 legacy、不可用 CUDA 与 Metal 检查。CPU · CUDA 构建的 CPU 路径。

## 证据与清理

完整 验证清单 包含版本、测试耗时、CLI 散列、互读与文件校验记录。补充检查位于 包核对、隔离自检、跨端脚本。构建命令是执行记录。复现可在干净工作树使用项目的标准脚本准备同版本依赖，再执行表中的定向测试。从两端先执行 `cross.py write` 后执行 `cross.py read`。探针脚本需要按执行记录准备相同目录与环境。

第三次提交的完整套件和 8 组复验 与 原始 C 的 28 组矩阵 分开保留。没有重跑匹配样本计时、全量 QOI 或第四版全套测试。既有性能测量 仅适用于 `7e22e2c`，本轮不能据此推断版本间提速。

两次验证合计清理 1,931,975,807 字节的构建目录、重复工具、解包副本和临时样本，按各文件逻辑大小统计。清单见 Windows 与 WSL2。保留已核对的包、实际 CLI、配置、日志、脚本及快照。原始 C 工作区、样本、原项目和正式集成工作树均未改动。
