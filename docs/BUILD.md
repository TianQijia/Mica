# Building Mica · 构建 Mica

[English installation](../README.md) · [中文安装](../README.zh-CN.md)

## English

Use an Apple silicon Mac with macOS 26 or newer, the macOS 26 SDK, Apple Clang, the Apple command line tools and Homebrew. Python 3.11+ is used for packaging and test fixtures. Use a recent Pillow with WebP, TIFF and animated image support for the full test suite. None of those development packages are needed to use a release.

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

The build downloads zlib-ng 2.2.4 from the upstream repository, checks its pinned SHA-256 and builds a static library. To reuse a local source archive, set SHPACK_ZNG_DIR to an absolute, trusted directory containing zng.tar.gz. The first-party model weights are embedded at build time. No private folders, training sets or test images are required.

- **make build** generates src/Mica Studio.app, src/archive/Mica Archive.app, build/bin/shc, build/bin/shpack and the native C decoder libraries under src/decoder.
- **make test** runs the codec, archive, nested-file, format, GPU and recovery checks. **make test-gui** adds offscreen AppKit integration tests and requires a graphical login. **make test-large** runs the memory and 16K tests with Metal and ample available RAM.
- **make package** builds two separate GUI ZIPs, a CLI ZIP, an unsigned GUI installer and SHA256SUMS.txt. It expands each artifact and validates the bundled files. **make release** runs build, test and package locally. It never uploads anything.
- The suite version comes from [VERSION](../VERSION). Component versions come from their Info.plist files. Move a previous dist/version directory aside before rebuilding the same release. Tag a new commit for every public release and keep the previous assets available.
- To inspect the C ABI see [shc.h](../src/decoder/shc.h) and [example.c](../src/decoder/example.c). The desktop builds use local ad hoc signatures. Distributing a Developer ID signed and notarized installer requires the publisher's own credentials.

## 中文

开发环境需要 Apple 芯片 Mac、macOS 26 或以上、macOS 26 SDK、Apple Clang、Apple 命令行工具及 Homebrew。打包和测试建议使用 Python 3.11 以上及支持 WebP、TIFF 和动画图片的 Pillow。运行已编译的发行版本无需这些开发依赖。

在终端依次执行上方命令，即可下载、编译、测试并打包。构建时会下载 zlib-ng 2.2.4，核对固定的 SHA-256 后静态编译。若已下载源码压缩包，可将 SHPACK_ZNG_DIR 设为包含 zng.tar.gz 的可信本地目录的绝对路径。程序编译时嵌入两份模型权重，测试图由脚本生成。

- **make build** 生成 src/Mica Studio.app、src/archive/Mica Archive.app、build/bin/shc、build/bin/shpack 和 src/decoder 下的原生解码库。
- **make test** 运行格式、嵌套归档、图像编解码、GPU 和错误恢复测试。**make test-gui** 追加 AppKit 集成测试，需要图形登录会话。**make test-large** 需要 Metal 和充足的可用内存，额外验证 16K 大图。
- **make package** 生成两个 GUI ZIP、独立 CLI ZIP、双应用 PKG 及校验文件，随后解包验证。**make release** 在本地完成构建、测试和打包，不会上传。
- 套件版本取自 [VERSION](../VERSION)，子工具版本取自各自的 Info.plist。同一版本再次打包前，请移走已有的 dist/版本号 目录。公开发布时建议每版使用单独的提交与标签，保留历史下载。
- C 接口见 [shc.h](../src/decoder/shc.h) 和 [example.c](../src/decoder/example.c)。默认编译使用本机临时签名，PKG 未签名。Developer ID 签名和 Apple 公证需发布者自己的开发者凭据。

## Continuous integration · 持续集成

[Tests](../.github/workflows/test.yml) run on pushes and pull requests to `main`. The [shared build](../.github/workflows/build.yml) runs on a GitHub-hosted macOS 26 arm64 runner with Python 3.13 and Pillow 11.3.0. It logs the SDK and Homebrew versions, builds all desktop targets, runs `make test`, expands the ZIPs and PKG, checks the notices and validates SHA-256 sums. Homebrew versions can change between runs. Compare the toolchain logs when results differ.

If Metal is unavailable, the GPU test checks that the CPU fallback leaves its inputs intact. A green check does not establish hardware performance. Use `make test-gui` and `make test-large` locally for GUI or memory changes. See [release procedure](RELEASING.md) and [benchmark protocol](BENCHMARK.md).

推送到 `main` 或向它提交 PR 都会触发[测试](../.github/workflows/test.yml)。[共用构建流程](../.github/workflows/build.yml)使用 GitHub 托管的 macOS 26 arm64 环境、Python 3.13 和 Pillow 11.3.0。流程记录 SDK 和 Homebrew 依赖版本，构建全部桌面目标，执行 `make test`，展开 ZIP 和 PKG，核对声明与 SHA-256。Homebrew 版本会变化，遇到差异时请对比工具链日志。

没有 Metal 设备时，GPU 测试会验证回退路径保留输入。通过自动测试无法证明实际硬件的性能。改动界面或内存管理时，请在本机补充 `make test-gui` 或 `make test-large`。详见[发布流程](RELEASING.md)和[基准测试](BENCHMARK.md)。
