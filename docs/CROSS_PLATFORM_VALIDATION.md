# GSC1/GSA1 cross-platform validation / 跨平台验证

The new CPU, Metal and CUDA backends share the GSC1/GSA1 wire formats. First-generation SHC/SHPACK remains a separate compatibility path. An encode result is allowed to differ in size or coefficients; the restored pixels and source files must be identical. A successful compile or a simulated device is not a native hardware execution.

新的 CPU、Metal 和 CUDA 后端共享 GSC1/GSA1 码流；第一代 SHC/SHPACK 保持独立兼容。不同后端允许产生不同大小或拟合系数，但还原后的像素／原文件必须完全一致。编译成功或模拟设备不等于真实硬件运行通过。

## Linux x86-64 build and distribution / Linux x86-64 构建与分发

Use Ubuntu 24.04 LTS (or a suitably recent glibc distribution), a C++17 compiler, Python 3.12+, CMake, Ninja, NASM and the documented Linux system development dependencies. The Linux builder uses the pinned image/archive libraries shared with the Windows build. A CPU-only build needs neither GPU libraries nor a driver. A CUDA build embeds compiled device modules and loads the NVIDIA driver dynamically; the end user must not need a CUDA Toolkit or NVRTC installation.

推荐 Ubuntu 24.04 LTS，需 C++17 编译器、Python 3.12+、CMake、Ninja、NASM 及 Linux 开发依赖。CPU-only 构建无 CUDA/Metal SDK 和显卡驱动依赖。CUDA 二进制内置 GPU 模块，运行时动态调用 NVIDIA 驱动，不需要 Toolkit 或 NVRTC。

```bash
sudo apt-get install build-essential cmake ninja-build nasm libssl-dev libicu-dev
python3 scripts/build-linux.py
python3 scripts/build-linux.py --cuda
python3 scripts/package-linux.py --build build/linux-x64
python3 scripts/package-linux.py --build build/linux-cuda-x64 --cuda
```

Packaging verifies both ELF files, direct dynamic dependencies, embedded device modules in CUDA builds, checksum, native backend capability matching the selected package mode, and executable startup from the extracted package. Inspect the printed runtime library list to confirm the target distribution supports those ABI versions.

打包会检查 ELF、动态依赖、CUDA 模块、文件校验和及解包后程序启动。请检查随包运行库列表，确认目标发行版 ABI 兼容。

## Exact native interchange / 原生后端互操作

The same standard-library test script writes portable ZIPs containing raw fixtures, independently verifiable expected samples, native GSC1 and GSA1 files, backend/host identity, and the per-member SHA-256 manifest. The files are generated on the actual selected backend; they are not checked into Git. Run the writer once on each available backend and copy each unchanged ZIP to every reader. Record **each actual read**; the diagonal alone does not establish interchange.

同一套 Python 标准库脚本在真实后端创建可交换 ZIP，包括输入样本、像素预期值、原生压缩文件、后端及机器信息、逐文件 SHA-256。不要把生成的二进制加入 Git。每个可用后端写一次，每个后端读取其他后端的原始 ZIP，记录实际测试结果；同机验证不代表跨机互操作。

```bash
# Set bindir to the exact build under test; Windows uses the same script.
python3 -B tests/cross_platform/test_backends.py write --bin build/bin --backend metal --label mac-metal --bundle mac-metal.zip
python3 -B tests/cross_platform/test_backends.py read --bin build/linux-x64/bin --backend cpu --label linux-cpu --bundle mac-metal.zip --out-json metal-to-linux-cpu.json

# Full CPU run, including legacy SPD1 and SHPACK1 plus absent-backend rejection.
python3 -B tests/cross_platform/test_backends.py selftest --bin build/linux-x64/bin --backend cpu --legacy --probe-unavailable cuda --probe-unavailable metal
# Add --large to the writer for a >1MP image and a >33 MiB cross-block ordinary file.
```

CPU writers must emit an actual mode-5 fitted record with at least one nonzero model coefficient. Source tests require profitable PNG/BMP/TIFF reconstruction methods alongside supported raw fallback. Independent Python scalar decoding, hand-authored legal image modes 3/4/5, metadata and transparent RGB channels, RGB/RGBA boundary cases, exact-source images, mixed directory archives, selective extraction, bad CRC/inner-record rejection and failure rollback are covered. The two previously recorded hardware ZIPs documented in [tests/cuda/INTEROP.md](../tests/cuda/INTEROP.md) may be passed to the same read command; their pinned ZIP digest is checked before reading. These are historical vectors, not evidence of a new writer test.

CPU 写入端必须实际输出非零拟合系数的 mode-5，不能使用原样存储假装拟合。支持的 PNG/BMP/TIFF 还原配方必须至少各实际使用一次，支持合法回退。验证内容包括独立标量解码、合法历史 mode 3/4/5、元数据、透明像素下颜色、边界、原件、混合归档、选取提取及损坏回滚。历史互操作 ZIP 可直接用同一读取命令验证，先检查固定 SHA-256；历史矢量不代表新编码端测试。

### Matrix / 矩阵

The initial native matrix was run at C/D/E commit `7e22e2ca81caa354c8632d9d08c307265f115f5f`, before the final validation and resource-budget patch. Linux CUDA was an actual RTX 5060 run under Ubuntu 24.04.4 LTS WSL2; a separate Debian 13 x86-64 CPU reader provides additional evidence. The seven writers each produced 14 pixel frames, 22 exact-source images and two mixed GSA archives. Every pass compares the independently expected pixels, source-file hashes, and archive members; it does not require identical compressed bytes across different encoders.

初始原生矩阵基于 C/D/E 提交；最终资源预算和验收补丁之前。Linux CUDA 为 RTX 5060、Ubuntu 24.04.4 LTS WSL2 真实硬件运行，另有 Debian 13 CPU 独立读端。每个写端生成 14 个像素帧、22 个原件与 2 个混合归档。通过表示预期像素、原件 SHA-256 和归档成员完全一致，不要求不同编码器输出字节相同。

| Writer → reader | Mac CPU C | Mac Metal C | Win CPU C | Win CUDA C | Linux WSL CPU C | Linux WSL CUDA C | Linux Debian CPU F1 |
|---|---|---|---|---|---|---|---|
| Mac CPU C | pass | pass | pass | pass | pass | pass | pass |
| Mac Metal C | pass | pass | pass | pass | pass | pass | pass |
| Win CPU C | pass | pass | pass | pass | pass | pass | pass |
| Win CUDA C | pass | pass | pass | pass | pass | pass | pass |
| Linux WSL CPU C | pass | pass | pass | pass | pass | pass | pass |
| Linux WSL CUDA C | pass | pass | pass | pass | pass | pass | pass |
| Linux Debian CPU (C + path fixes) | pass | pass | pass | pass | pass | pass | pass |

Mac's native C JSON evidence and the final integrated Debian reader evidence live in [the interop report directory](../benchmark/2027-01-01-cross-platform-codec/interop/). The Windows/WSL native C reader evidence is in [the complete native Windows/WSL report](../benchmark/2027-01-01-cross-platform-codec/windows-wsl-c/README.md), including 28 raw reader JSON records and all timed variants. See the [benchmark index](../benchmark/2027-01-01-cross-platform-codec/README.md) for the matched-sample comparisons. All 49 native writer/reader combinations passed (the first six reader columns at stock C; Debian read column was tested on F1, whose exact source tree is the third commit `9a5632bc182faef3f3e8b80c3197300a6cc70223`). This is not a claim that every row was reread on every later scheduling change. Bare-metal Linux CUDA and Ubuntu 22.04 are not validated. The exact third Mac native reread [report](../benchmark/2027-01-01-cross-platform-codec/interop/mac-third-exact-9a5632b/README.md) independently passed 14 current writer→third reader groups, four historical groups and four newly written third→third CPU/Metal groups, with all AUTO/SCALAR/NATIVE CTests passing (27/27).

Hosted CI covers CPU writers/readers on all three operating systems, plus Linux CUDA module compilation, package dependency checks and CPU/no-driver operation. Genuine GPU writer and reader cells must come from actual hardware executions. WSL2 Ubuntu with a real GPU is a valid Linux CUDA execution environment, but report it explicitly rather than saying bare-metal Linux was tested.

托管 CI 负责三平台 CPU 互读和 Linux CUDA 编译、打包、无驱动 CPU 回退。GPU 矩阵必须用真实硬件验证。Ubuntu WSL2 若真实调用 NVIDIA GPU，属于 Linux CUDA 验证，但需明确标记为 WSL2，不声称裸机 Linux 已测。

The first integrated F1 GitHub workflow [run 53096658056](https://github.com/TianQijia/Mica/actions/runs/53096658056) completed all seven native CPU/CUDA-build jobs successfully, including Ubuntu 24.04 built and extracted package no-driver runtime tests, three CPU writers and three readers verifying each writer. The Linux CUDA build job intentionally has no physical GPU test. Later commits must pass their own workflow.


## Performance comparison / 性能对比

Use the same **local original source tree** for every run. The archive benchmark records an input path/size/SHA-256 manifest, exact binary SHA-256, supplied commit and build flags, host, capability query, jobs, verified pack, separate verify and verified unpack timing, archive bytes and peak host resident memory. Compare only the same manifest and preset; GPU timing requires a real GPU run. SPD1 is the fixed first-generation independent CPU archive path and may choose ordinary storage for unprofitable inputs, so the result is an end-to-end archive comparison, not a microbenchmark of the core image algorithm.

使用同一份本地原始文件树。基准脚本记录输入文件名/大小/哈希、二进制哈希、提交和编译选项、硬件、线程预算、打包及独立校验和解包时间、归档大小和峰值内存。仅比较相同的输入清单与档位。SPD1 使用第一代固定编码器独立 CPU 归档路径，仍可能按收益回退普通存储；因此是端到端归档性能而不是单独像素内核跑分。

```sh
python3 scripts/benchmark-cross-platform.py ./corpus --shpack build/linux-x64/bin/shpack \
  --backend spd1 --jobs 1 --runs 3 --commit "$SHA" --build-flags "GCC Release" --out spd1.json
python3 scripts/benchmark-cross-platform.py ./corpus --shpack build/linux-x64/bin/shpack \
  --backend cpu --jobs 1 --runs 3 --commit "$SHA" --build-flags "GCC Release" \
  --expect-manifest "$CORPUS_SHA" --out spd2-cpu-1.json
python3 scripts/benchmark-cross-platform.py ./corpus --shpack build/linux-x64/bin/shpack \
  --backend cpu --jobs 4 --runs 3 --commit "$SHA" --build-flags "GCC Release" \
  --expect-manifest "$CORPUS_SHA" --out spd2-cpu-4.json
```

For the same archive workload, repeat with `--backend metal` or `--backend cuda` and label the actual OS/hardware. Device memory budgets are not total process RSS or driver memory. No measurement is reported by this guide until the commands have actually run.

For Linux install GNU `time` for isolated child peak RSS; macOS uses BSD `/usr/bin/time -l`, and Windows uses the live child process working-set counters. Keep benchmark invocations sequential to avoid competing workloads. The separate pixel benchmark uses Pillow only to verify normalized straight RGBA SHA-256, not to encode the archive.

```sh
# Compare equivalent per-file CLI startup/encode/write/verify/decode/read.
python3 scripts/benchmark-pixels-cross-platform.py ./corpus --shc build/linux-x64/bin/shc \
  --backend spd1 --runs 3 --commit "$SHA" --build-flags "GCC Release" --out pixels-spd1.json
python3 scripts/benchmark-pixels-cross-platform.py ./corpus --shc build/linux-x64/bin/shc \
  --backend cpu --runs 3 --commit "$SHA" --build-flags "GCC Release" --out pixels-spd2-cpu.json
# Native GSC1 batch modes are separately labelled because they amortize startup.
python3 scripts/benchmark-pixels-cross-platform.py ./corpus --shc build/linux-x64/bin/shc \
  --backend cpu --batch-jobs 4 --runs 3 --commit "$SHA" --build-flags "GCC Release" --out pixels-spd2-cpu-batch4.json
```

以上像素基准将旧 SPD1 与新 GSC1 逐文件执行的编码／独立校验／解码耗时和体积对比，并用 Pillow 仅验证 RGBA 哈希。原生批量的 startup 开销不同，所以另单独报告；不能将其当成同等的单文件内核跑分。Linux 需要 GNU time，macOS 用 BSD time，Windows 查询实际进程峰值工作集。请顺序运行，避免不同测试抢占 CPU/GPU 和 I/O。

## Host SIMD policy / CPU SIMD 策略

CMake `-DMICA_SPD2_SIMD=AUTO|SCALAR|NATIVE` and the macOS shell build environment `MICA_SPD2_SIMD=AUTO|SCALAR|NATIVE` select the portable SPD2 host dot-product implementation. AUTO uses SSE2 on x86-64 and the compiler-optimized portable implementation on ARM64; explicit NEON is available with NATIVE on ARM64. SCALAR is the portable reference, including normal compiler optimization. This choice does not change the wire format or arithmetic results. Direct feature and fitted RGB/RGBA frame equality is tested by `spd2_simd`. Real whole-frame measurements vary; explicit NEON did not improve the measured M4 run, so it is not the default.

CMake 和 macOS shell 构建均支持 `MICA_SPD2_SIMD=AUTO|SCALAR|NATIVE`。AUTO 在 x86-64 用 SSE2；ARM64 默认采用编译器优化的可移植实现，NATIVE 明确启用 NEON；SCALAR 保留通用参考实现及普通编译器优化。算法计算及码流不变；实际 M4 测试的显式 NEON 没有获得整帧加速，因此不默认启用。

The actual Debian 13 test packages and ABI evidence are described in [the integrated Linux validation report](../benchmark/2027-01-01-cross-platform-codec/linux-debian13-F/README.md). The package contains `RUNTIME-LIBRARIES.txt` with direct dependencies and version requirements. Build against the target distribution's ICU ABI; a Debian 13 build is not an Ubuntu package.
