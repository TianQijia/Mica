# Third-party notices · 第三方声明

This software is based in part on the work of the Independent JPEG Group.

Mica’s own code and documentation use the [MIT License](LICENSE). Keep the MIT notice and the applicable third-party notices when redistributing Mica. For AI-assisted development, research references, model hashes and training artwork credits, see [Provenance](docs/PROVENANCE.md).

Mica 自有代码和文档采用 [MIT 许可证](LICENSE)。再分发时请保留 MIT 声明及适用的第三方声明。有关 AI 辅助开发、研究文献、模型哈希和训练作品署名，参见[来源记录](docs/PROVENANCE.md)。

## Optional CUDA Backend · 可选 CUDA 后端

The Windows x64 and Linux x64 CUDA builds use [NVIDIA NVRTC 12.9.86](https://pypi.org/project/nvidia-cuda-nvrtc-cu12/12.9.86/) as a build tool under the [CUDA Toolkit license](https://docs.nvidia.com/cuda/archive/12.9.1/eula/index.html). The [build helper](scripts/cuda-kernels.py) checks the wheel digest and keeps the compiler and license on the build host. Runtime code uses the installed NVIDIA driver. The CUDA kernels are Mica source. No NVRTC binaries, nvCOMP binaries or third-party GPU codec sources are shipped in the release packages.

Windows x64 与 Linux x64 的 CUDA 构建在编译期使用 NVIDIA NVRTC 12.9.86 编译自有 CUDA 内核。构建机保留编译器和许可文本，运行时仅动态调用系统已安装的 NVIDIA 驱动。发行包不分发 NVRTC、nvCOMP 或其他项目的 GPU 编解码源码。设计参考与复测方法见 [CUDA 文档](docs/CUDA.md)。

## Linked libraries · 链接库

Mica 2.0.0 links JPEG XL, WebP, Zstandard and zlib-ng into the unified application and CLI as well as the compatibility tools (Studio 1.6, Archive 1.7 and SHC decoder 1.3). The [JPEG XL build](scripts/build-jxl.sh) pins libjxl, Highway, Brotli and skcms. The [PNG reconstruction build](scripts/macos/build-zng.sh) pins zlib-ng. Both scripts check the source archives against fixed SHA-256 digests. Homebrew versions in the table describe the local macOS validation host and may differ on CI; Windows and Linux builds compile the pinned static library versions from source. For a particular download, see its `THIRD-PARTY.txt` and [release build log](https://github.com/TianQijia/Mica/actions/workflows/release.yml).

Mica 2.0.0 的统一桌面端、命令行及第一代兼容工具（Studio 1.6、Archive 1.7 和 SHC 解码库 1.3）均静态集成 JPEG XL、WebP、Zstandard 与 zlib-ng 相关库。[JPEG XL 构建脚本](scripts/build-jxl.sh)固定 libjxl、Highway、Brotli 和 skcms 的来源版本，[PNG 重建构建脚本](scripts/macos/build-zng.sh)固定 zlib-ng 的版本，并核对源码包的 SHA-256。表中部分版本号反映 macOS 本地验证环境，Windows 与 Linux 构建统一从锁定的上游源码静态编译。各下载包的实际版本和声明见包内 `THIRD-PARTY.txt` 及相应的[发布构建日志](https://github.com/TianQijia/Mica/actions/workflows/release.yml)。

| Library · 库 | Where used · 用途 | Upstream notices · 上游声明 |
|---|---|---|
| libjpeg-turbo 3.1.4.1 | Studio / `shc`, native SHC library / 原生 SHC 库, Archive / `shpack` via `libshc.a` | [IJG and Modified BSD](https://github.com/libjpeg-turbo/libjpeg-turbo/blob/3.1.4.1/LICENSE.md) · [Local 3.1.4.1 snapshot / 本机构建版本声明](src/decoder/THIRD-PARTY.txt) |
| libpng 1.6.53 | Studio / `shc`, Archive / `shpack` | [PNG Reference Library License](https://github.com/pnggroup/libpng/blob/v1.6.53/LICENSE) |
| WebP 1.6.0 | `libwebp`, `libsharpyuv` · WebP input, WBP1 and WebP reconstruction / WebP 输入、WBP1 编解码和 WebP 文件重建 | [BSD 3-Clause](https://github.com/webmproject/libwebp/blob/v1.6.0/COPYING) · [Patent grant / 专利授权](https://github.com/webmproject/libwebp/blob/v1.6.0/PATENTS) |
| libjxl 0.13.0 | JPEG XL input and JXL1, including the thread runner and color management / JPEG XL 输入和 JXL1 编解码，含线程调度与色彩管理 | [BSD 3-Clause](https://github.com/libjxl/libjxl/blob/v0.13.0/LICENSE) · [Additional IP Rights Grant / 附加专利授权](https://github.com/libjxl/libjxl/blob/v0.13.0/PATENTS) |
| Highway 1.2.0 | SIMD operations in libjxl / libjxl 向量运算 | [Apache 2.0](https://github.com/google/highway/blob/1.2.0/LICENSE) or / 或 [BSD 3-Clause](https://github.com/google/highway/blob/1.2.0/LICENSE-BSD3) |
| Brotli 1.2.1 | Compression and decompression in libjxl / libjxl 内部压缩和解压 | [MIT](https://github.com/google/brotli/blob/v1.2.1/LICENSE) |
| skcms `96d9171c94b937a1b5f0293de7309ac16311b722` | Color management in libjxl / libjxl 色彩管理 | [BSD 3-Clause](https://github.com/google/skcms/blob/96d9171c94b937a1b5f0293de7309ac16311b722/LICENSE) |
| Zstandard 1.5.7 | Archive / `shpack` | [BSD 3-Clause](https://github.com/facebook/zstd/blob/v1.5.7/LICENSE) |
| zlib-ng 2.2.4 | Archive / `shpack` · PNG reconstruction / PNG 重建 | [zlib-ng license](https://github.com/zlib-ng/zlib-ng/blob/2.2.4/LICENSE.md) |
| System zlib · 系统 zlib | Studio / `shc`, native SHC decoder / 原生 SHC 解码器, Archive / `shpack` | [zlib license](https://zlib.net/zlib_license.html) |

The macOS builds use system zlib and Apple system APIs, including AppKit, Core Graphics, Image I/O, CommonCrypto and optionally Metal for archive compression. The operating system supplies these components. To check the static libraries used by a specific build, review the [Studio](scripts/macos/build-studio.sh), [native decoder](src/decoder/build-mac.sh), [Archive](scripts/macos/build-archive.sh) and [zlib-ng](scripts/macos/build-zng.sh) scripts. `otool -L` reports dynamic dependencies only.

macOS 构建还使用系统提供的 zlib、AppKit、Core Graphics、Image I/O、CommonCrypto 等组件，归档压缩可选用 Metal。核对静态链接项时请查看上方链接的 Studio、原生解码库、Archive、JPEG XL 和 zlib-ng 构建脚本。`otool -L` 仅显示动态依赖。

## Windows

| Component · 组件 | Version · 版本 | Role · 用途 |
|---|---|---|
| [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215) | 20261215 UCRT | Compiler and static runtime · 编译器与静态运行库。LLVM Apache 2.0 with LLVM Exceptions and MinGW-w64 notices in the ZIP |
| [zlib](https://github.com/madler/zlib/blob/v1.3.2/LICENSE) | 1.3.2 | zlib license · 静态库 |
| [NASM](https://www.nasm.us/) | 3.01 | libjpeg-turbo SIMD build only · 仅构建时使用，BSD |
| [resvg-py](https://github.com/baseplate-admin/resvg-py) and [Pillow](https://github.com/python-pillow/Pillow) | 0.6.0 and 13.0.0 | Build the icon from the shared SVG and generate test fixtures · 构建图标和测试数据，MIT and HPND |

The [Windows build](scripts/build-windows.py) pins the source revisions above, uses zlib 1.3.2 and builds static codec libraries separately for i686 and x86_64. The [Windows packaging script](scripts/package_windows.py) includes the library notices and LLVM-MinGW runtime notices. Windows supplies Win32, WIC, GDI+, BCrypt, DXGI and Direct3D 11. The build tool compiles the HLSL shaders before shipping.

[Windows 构建](scripts/build-windows.py) 固定上述编解码库源码版本和 zlib 1.3.2，分别为 i686 和 x86_64 编译静态库。[Windows 打包脚本](scripts/package_windows.py) 汇总各库及 LLVM-MinGW 运行库声明。Win32、WIC、GDI+、BCrypt、DXGI 和 Direct3D 11 由系统提供。HLSL 着色器在构建时编译。

## Distribution files · 发行包文件

Starting with Mica 1.0.1, macOS application bundles include `LICENSE.txt`, `THIRD-PARTY.txt` and `PROVENANCE.md` under `Contents/Resources/` (Mica 2.0.0 ships the unified `Mica.app` bundle). The [packaging script](scripts/bundle-notices.sh) includes the notices from the installed libraries and the [system zlib credit](src/decoder/ZLIB-LICENSE.txt) before signing. The CLI archives on macOS and Linux and the portable ZIPs on Windows include the shared license and third-party files beside the executables.

从 Mica 1.0.1 起，macOS 应用包的 `Contents/Resources/` 均带有 `LICENSE.txt`、`THIRD-PARTY.txt` 和 `PROVENANCE.md`（Mica 2.0.0 发布统一的 `Mica.app`）。[打包脚本](scripts/bundle-notices.sh)在签名前汇总实际安装的库声明及[系统 zlib 署名](src/decoder/ZLIB-LICENSE.txt)。macOS、Linux 独立 CLI 压缩包与 Windows 便携包也将这些公共许可声明随可执行文件一并分发。

Since 1.1.0, both application bundles include the JPEG XL dependency notices in `THIRD-PARTY.txt`. The native decoder build also generates `src/decoder/LICENSE-jxl-webp.txt` for use alongside `LICENSE-turbojpeg.md`, `README.ijg` and `ZLIB-LICENSE.txt` when distributing `libshc.a` or `libshc.dylib`.

从 1.1.0 起，两个应用包的 `THIRD-PARTY.txt` 均包含 JPEG XL 相关依赖的声明。原生解码库构建时还会生成 `src/decoder/LICENSE-jxl-webp.txt`，单独分发 `libshc.a` 或 `libshc.dylib` 时可与 `LICENSE-turbojpeg.md`、`README.ijg` 和 `ZLIB-LICENSE.txt` 一同附上。
