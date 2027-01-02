# Building Mica · 构建 Mica

[English installation](../README.md) · [中文安装](../README.zh-CN.md) · [Windows x86 / x64](WINDOWS.md)

**Windows** uses [build-windows.py](../scripts/build-windows.py) with LLVM-MinGW and CMake. See [Windows instructions · Windows 构建与打包](WINDOWS.md) for the prerequisites, test commands and portable ZIPs.

For the opt-in [Windows x64 CUDA package](CUDA.md), use `python -B scripts/build-windows.py --cuda --arch x64 --benchmark --test --package` on a supported device. 不带 `--cuda` 的构建继续生成标准版。包含 Viewer 和命令行的 CUDA 便携包位于 `dist/cuda/`。

The Apple silicon build includes the [Metal backend](METAL.md#english). Run `make test-metal` on a Mac with a GPU. [Metal 单图和原件归档](METAL.md)随 macOS 命令行一起编译，`./scripts/macos/test-metal.sh --large` 还会验证全量 QOI 图片和大归档。

## macOS · English

Mica 2 builds the unified app and CLI alongside the compatibility tools and the native SHC decoder. Use an Apple silicon Mac with macOS 26 or newer, the macOS 26 SDK, Apple Clang, the Apple command line tools and Homebrew. Packaging and test fixtures use Python 3.11+ and a recent Pillow with WebP, TIFF and animation support. Release binaries run without these development packages.

~~~sh
git clone https://github.com/TianQijia/Mica.git
cd Mica
brew install cmake jpeg-turbo libpng webp zstd
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install 'Pillow>=11'
make build
make test
make package
~~~

### What the build downloads

On first use, [build-jxl.sh](../scripts/build-jxl.sh) downloads libjxl 0.13.0, Highway 1.2.0, Brotli 1.2.1 and a pinned skcms revision. It verifies the SHA-256 of each download and cached source archive, then builds `build/jxl/libmica-jxl.a`, headers and `THIRD-PARTY.txt`. To reuse this directory elsewhere, export `MICA_JXL_DIR` with its absolute path before running both the build and the tests. Homebrew supplies WebP. The [JPEG XL test helper](../tests/integration/jxl_fixture.cpp) links the same static library, so the tests need neither `cjxl` nor a Pillow JPEG XL plug-in.

[build-zng.sh](../scripts/macos/build-zng.sh) checks the pinned SHA-256 of zlib-ng 2.2.4 and builds it statically. To reuse a local source archive, set `SHPACK_ZNG_DIR` to an absolute, trusted directory containing `zng.tar.gz`. The build embeds Mica's model weights. The tests generate their own inputs.

### Products and checks

- **make build** produces `build/macos/mica/Mica.app`, the `mica`, `shc` and `shpack` executables under `build/bin`, the compatibility apps and the C decoder. The embedded `Contents/Helpers/mica` must match `build/bin/mica` byte for byte.
- **make test** checks codec and archive round trips, nested files, GPU fallback and recovery. The [format tests](../tests/integration/test_parity.py) cover static WebP and JPEG XL, hidden RGB, animation, high bit depth and truncated files. **make test-gui** adds offscreen AppKit integration tests and requires a graphical login. **make test-large** runs the memory and 16K tests with Metal and ample available RAM.
- **make package** builds one Mica.app ZIP, a CLI ZIP, an unsigned GUI installer and SHA256SUMS.txt. It expands each artifact and validates the bundled files. **make release** runs build, test and package locally. It never uploads anything.
- The suite version comes from [VERSION](../VERSION). The app, CLI tools and downloads use that same version. The decoder ABI is independent. Move a previous dist/version directory aside before rebuilding the same release. Tag a new commit for every public release and keep the previous assets available.
- Both `libshc.a` and `libshc.dylib` include the JPEG XL and WebP codecs. A static client can compile [example.c](../src/decoder/example.c) as C, then link its object with `clang++`, `src/decoder/libshc.a`, `-lz` and `-Wl,-dead_strip`. See [shc.h](../src/decoder/shc.h) for the C ABI and [architecture](ARCHITECTURE.md) for stream compatibility.
- The desktop builds use local ad hoc signatures. Distributing a Developer ID signed and notarized installer requires the publisher's own credentials.

## macOS · 中文

Mica 2 构建统一应用和命令行，并保留兼容工具与原生 SHC 解码库。开发环境需要 Apple 芯片 Mac、macOS 26 或以上、macOS 26 SDK、Apple Clang、Apple 命令行工具及 Homebrew。打包和测试使用 Python 3.11 以上及支持 WebP、TIFF 和动画图片的新版 Pillow。运行发行版无需这些开发依赖。

在终端依次执行上方命令，即可下载、编译、测试并打包。

### 构建时下载的依赖

[build-jxl.sh](../scripts/build-jxl.sh) 首次运行时下载 libjxl 0.13.0、Highway 1.2.0、Brotli 1.2.1 和固定提交的 skcms。脚本对新下载和缓存的源码包逐一核对 SHA-256，生成 `build/jxl/libmica-jxl.a`、头文件和 `THIRD-PARTY.txt`。如需复用其他位置的构建目录，请在构建和测试前将环境变量 `MICA_JXL_DIR` 设为该目录的绝对路径。WebP 由 Homebrew 提供。[JPEG XL 测试工具](../tests/integration/jxl_fixture.cpp)链接同一份静态库，无需安装 `cjxl` 或 Pillow 的 JPEG XL 插件。

[build-zng.sh](../scripts/macos/build-zng.sh) 下载 zlib-ng 2.2.4，核对固定的 SHA-256 后静态编译。若已有源码压缩包，可将 `SHPACK_ZNG_DIR` 设为包含 `zng.tar.gz` 的可信本地目录的绝对路径。构建时嵌入 Mica 模型权重，测试脚本自行生成输入文件。

### 构建产物与检查

- **make build** 生成 `build/macos/mica/Mica.app`、`build/bin` 下的 `mica`、`shc`、`shpack`、兼容应用与解码库。包内 `Contents/Helpers/mica` 必须与 `build/bin/mica` 逐字节相同。
- **make test** 验证图像和归档往返、嵌套文件、GPU 回退与错误恢复。[格式测试](../tests/integration/test_parity.py)覆盖静态 WebP 和 JPEG XL、透明处的 RGB、动画、高位深与截断文件。**make test-gui** 追加 AppKit 集成测试，需要图形登录会话。**make test-large** 需要 Metal 和充足的可用内存，额外验证 16K 大图。
- **make package** 生成 Mica.app ZIP、独立 CLI ZIP、单应用 PKG 及校验文件，随后解包验证。**make release** 在本地完成构建、测试和打包，不会上传。
- 套件版本取自 [VERSION](../VERSION)，新版应用、命令行和下载包共用该版本号，解码器 ABI 单独管理。同一版本再次打包前，请移走已有的 dist/版本号 目录。公开发布时建议每版使用单独的提交与标签，保留历史下载。
- `libshc.a` 和 `libshc.dylib` 均已内置 JPEG XL 和 WebP 编解码库。静态链接时可先按 C 语言编译 [example.c](../src/decoder/example.c)，再用 `clang++` 将目标文件与 `src/decoder/libshc.a` 链接，附加 `-lz` 和 `-Wl,-dead_strip`。C 接口见 [shc.h](../src/decoder/shc.h)，码流兼容性见[架构说明](ARCHITECTURE.md)。
- 默认编译使用本机临时签名，PKG 未签名。Developer ID 签名和 Apple 公证需发布者自己的开发者凭据。

## Continuous integration · 持续集成

[Tests](../.github/workflows/test.yml) run on pushes and pull requests to `main`. The [shared build](../.github/workflows/build.yml) runs on a GitHub-hosted macOS 26 arm64 runner with Python 3.13 and Pillow 11.3.0. It logs the SDK and Homebrew versions, builds all desktop targets, runs `make test`, expands the ZIPs and PKG, checks the notices and validates SHA-256 sums. Homebrew versions can change between runs. Compare the toolchain logs when results differ.

If Metal is unavailable, the legacy GPU test checks that CPU fallback leaves its inputs intact. Native SPD2 CPU tests do not require a GPU. Device-specific Metal/CUDA execution tests still require real hardware; a compile or green hosted check does not establish GPU runtime or performance. See the [cross-platform CLI build, package and interchange instructions](CROSS_PLATFORM_VALIDATION.md). Use `make test-gui` and `make test-large` locally for GUI or memory changes. See [release procedure](RELEASING.md) and [benchmark protocol](BENCHMARK.md).

推送到 `main` 或向它提交 PR 都会触发[测试](../.github/workflows/test.yml)。[共用构建流程](../.github/workflows/build.yml)使用 GitHub 托管的 macOS 26 arm64 环境、Python 3.13 和 Pillow 11.3.0。流程记录 SDK 和 Homebrew 依赖版本，构建全部桌面目标，执行 `make test`，展开 ZIP 和 PKG，核对声明与 SHA-256。Homebrew 版本会变化，遇到差异时请对比工具链日志。

没有 Metal 设备时，旧格式 GPU 测试会验证回退路径保留输入。原生 SPD2 CPU 测试无 GPU 依赖。Metal/CUDA 实机测试仍需真实 GPU；仅编译或托管 CI 通过不代表 GPU 运行或性能已经验证。详见[跨平台 CLI 构建、分发与互操作](CROSS_PLATFORM_VALIDATION.md)。改动界面或内存管理时，请在本机补充 `make test-gui` 或 `make test-large`。详见[发布流程](RELEASING.md)和[基准测试](BENCHMARK.md)。

## Linux x86-64 CLI / Linux x86-64 命令行

Use Ubuntu 24.04 LTS or an ABI-compatible Linux distribution with Python 3.12+, C++17, CMake, Ninja, NASM, Curl, OpenSSL development files and ICU development files. Build with `python3 scripts/build-linux.py` (CPU-only) or `python3 scripts/build-linux.py --cuda` (CPU fallback plus embedded CUDA modules); add `--test` for no-device tests or `--gpu-tests` only on a real CUDA device. The generated outputs are `build/linux-x64/bin` and `build/linux-cuda-x64/bin`. See [packaging and validation](CROSS_PLATFORM_VALIDATION.md).

建议 Ubuntu 24.04 LTS 或 ABI 兼容系统。安装 Python 3.12+、C++17 编译器、CMake、Ninja、NASM、Curl、OpenSSL/ICU 开发库。CPU-only 使用 `python3 scripts/build-linux.py`，CPU+CUDA 使用 `python3 scripts/build-linux.py --cuda`；`--test` 不要求 GPU，`--gpu-tests` 仅在真实 CUDA 设备上运行。输出分别位于 `build/linux-x64/bin` 与 `build/linux-cuda-x64/bin`。详见[打包与验证](CROSS_PLATFORM_VALIDATION.md)。

The Linux legacy Studio pixel path does not have the OS image decoders provided by macOS/Windows, so consult `shc --formats` for its subset (not legacy HEIF/GIF/AVIF/TIFF pixel import). GSC/GSA exact-source support for these original files is a distinct path. No previous macOS/Windows SHC/SHPACK reader is removed.

Linux 第一代 Studio 像素导入不具备 Mac/Windows 的 OS 解码器；请用 `shc --formats` 查询实际支持子集（第一代 HEIF/GIF/AVIF/TIFF 像素导入暂不支持）。GSC/GSA 原件归档是独立路径。原有 Mac/Windows SHC/SHPACK 读取能力不移除。
