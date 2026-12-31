# Building Mica · 构建 Mica

[English installation](../README.md) · [中文安装](../README.zh-CN.md) · [Windows x86 / x64](WINDOWS.md)

**Windows** uses [build-windows.py](../scripts/build-windows.py) with LLVM-MinGW and CMake. See [Windows instructions · Windows 构建与打包](WINDOWS.md) for the prerequisites, test commands and portable ZIPs.

For the opt-in [Windows x64 NVIDIA CLI](CUDA.md), use `python -B scripts/build-windows.py --cuda --arch x64 --benchmark --test --package` on a supported device. 不带 `--cuda` 的构建继续生成标准版。预览版的独立安装包位于 `dist/cuda/`。

The Apple silicon build includes the [Metal CLI preview](METAL.md#english). Run `make test-metal` on a Mac with a GPU. [Metal 单图和原件归档](METAL.md)随 macOS 命令行一起编译，`./scripts/macos/test-metal.sh --large` 还会验证全量 QOI 图片和大归档。

## macOS · English

Mica 1.3.0 builds Studio 1.6, Archive 1.7 and the native SHC decoder 1.3. Use an Apple silicon Mac with macOS 26 or newer, the macOS 26 SDK, Apple Clang, the Apple command line tools and Homebrew. Packaging and test fixtures use Python 3.11+ and a recent Pillow with WebP, TIFF and animation support. Release binaries run without these development packages.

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

- **make build** generates build/macos/studio/Mica Studio.app, build/macos/archive/Mica Archive.app, build/bin/shc, build/bin/shpack and the native C decoder libraries under src/decoder.
- **make test** checks codec and archive round trips, nested files, GPU fallback and recovery. The [format tests](../tests/integration/test_parity.py) cover static WebP and JPEG XL, hidden RGB, animation, high bit depth and truncated files. **make test-gui** adds offscreen AppKit integration tests and requires a graphical login. **make test-large** runs the memory and 16K tests with Metal and ample available RAM.
- **make package** builds two separate GUI ZIPs, a CLI ZIP, an unsigned GUI installer and SHA256SUMS.txt. It expands each artifact and validates the bundled files. **make release** runs build, test and package locally. It never uploads anything.
- The suite version comes from [VERSION](../VERSION). Component versions come from their Info.plist files. Move a previous dist/version directory aside before rebuilding the same release. Tag a new commit for every public release and keep the previous assets available.
- Both `libshc.a` and `libshc.dylib` include the JPEG XL and WebP codecs. A static client can compile [example.c](../src/decoder/example.c) as C, then link its object with `clang++`, `src/decoder/libshc.a`, `-lz` and `-Wl,-dead_strip`. See [shc.h](../src/decoder/shc.h) for the C ABI and [architecture](ARCHITECTURE.md) for stream compatibility.
- The desktop builds use local ad hoc signatures. Distributing a Developer ID signed and notarized installer requires the publisher's own credentials.

## macOS · 中文

Mica 1.3.0 包含 Studio 1.6、Archive 1.7 和原生 SHC 解码库 1.3。开发环境需要 Apple 芯片 Mac、macOS 26 或以上、macOS 26 SDK、Apple Clang、Apple 命令行工具及 Homebrew。打包和测试使用 Python 3.11 以上及支持 WebP、TIFF 和动画图片的新版 Pillow。运行发行版无需这些开发依赖。

在终端依次执行上方命令，即可下载、编译、测试并打包。

### 构建时下载的依赖

[build-jxl.sh](../scripts/build-jxl.sh) 首次运行时下载 libjxl 0.13.0、Highway 1.2.0、Brotli 1.2.1 和固定提交的 skcms。脚本对新下载和缓存的源码包逐一核对 SHA-256，生成 `build/jxl/libmica-jxl.a`、头文件和 `THIRD-PARTY.txt`。如需复用其他位置的构建目录，请在构建和测试前将环境变量 `MICA_JXL_DIR` 设为该目录的绝对路径。WebP 由 Homebrew 提供。[JPEG XL 测试工具](../tests/integration/jxl_fixture.cpp)链接同一份静态库，无需安装 `cjxl` 或 Pillow 的 JPEG XL 插件。

[build-zng.sh](../scripts/macos/build-zng.sh) 下载 zlib-ng 2.2.4，核对固定的 SHA-256 后静态编译。若已有源码压缩包，可将 `SHPACK_ZNG_DIR` 设为包含 `zng.tar.gz` 的可信本地目录的绝对路径。构建时嵌入 Mica 模型权重，测试脚本自行生成输入文件。

### 构建产物与检查

- **make build** 生成 build/macos/studio/Mica Studio.app、build/macos/archive/Mica Archive.app、build/bin/shc、build/bin/shpack 和 src/decoder 下的原生解码库。
- **make test** 验证图像和归档往返、嵌套文件、GPU 回退与错误恢复。[格式测试](../tests/integration/test_parity.py)覆盖静态 WebP 和 JPEG XL、透明处的 RGB、动画、高位深与截断文件。**make test-gui** 追加 AppKit 集成测试，需要图形登录会话。**make test-large** 需要 Metal 和充足的可用内存，额外验证 16K 大图。
- **make package** 生成两个 GUI ZIP、独立 CLI ZIP、双应用 PKG 及校验文件，随后解包验证。**make release** 在本地完成构建、测试和打包，不会上传。
- 套件版本取自 [VERSION](../VERSION)，子工具版本取自各自的 Info.plist。同一版本再次打包前，请移走已有的 dist/版本号 目录。公开发布时建议每版使用单独的提交与标签，保留历史下载。
- `libshc.a` 和 `libshc.dylib` 均已内置 JPEG XL 和 WebP 编解码库。静态链接时可先按 C 语言编译 [example.c](../src/decoder/example.c)，再用 `clang++` 将目标文件与 `src/decoder/libshc.a` 链接，附加 `-lz` 和 `-Wl,-dead_strip`。C 接口见 [shc.h](../src/decoder/shc.h)，码流兼容性见[架构说明](ARCHITECTURE.md)。
- 默认编译使用本机临时签名，PKG 未签名。Developer ID 签名和 Apple 公证需发布者自己的开发者凭据。

## Continuous integration · 持续集成

[Tests](../.github/workflows/test.yml) run on pushes and pull requests to `main`. The [shared build](../.github/workflows/build.yml) runs on a GitHub-hosted macOS 26 arm64 runner with Python 3.13 and Pillow 11.3.0. It logs the SDK and Homebrew versions, builds all desktop targets, runs `make test`, expands the ZIPs and PKG, checks the notices and validates SHA-256 sums. Homebrew versions can change between runs. Compare the toolchain logs when results differ.

If Metal is unavailable, the legacy GPU test checks that CPU fallback leaves its inputs intact. The separate GSC1 and GSA1 tests require a GPU. A green check does not establish hardware performance. Use `make test-gui` and `make test-large` locally for GUI or memory changes. See [release procedure](RELEASING.md) and [benchmark protocol](BENCHMARK.md).

推送到 `main` 或向它提交 PR 都会触发[测试](../.github/workflows/test.yml)。[共用构建流程](../.github/workflows/build.yml)使用 GitHub 托管的 macOS 26 arm64 环境、Python 3.13 和 Pillow 11.3.0。流程记录 SDK 和 Homebrew 依赖版本，构建全部桌面目标，执行 `make test`，展开 ZIP 和 PKG，核对声明与 SHA-256。Homebrew 版本会变化，遇到差异时请对比工具链日志。

没有 Metal 设备时，旧格式 GPU 测试会验证回退路径保留输入。GSC1 和 GSA1 的独立测试需要真机 GPU。通过自动测试无法证明实际硬件的性能。改动界面或内存管理时，请在本机补充 `make test-gui` 或 `make test-large`。详见[发布流程](RELEASING.md)和[基准测试](BENCHMARK.md)。
