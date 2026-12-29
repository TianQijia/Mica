# Third-party notices · 第三方声明

This software is based in part on the work of the Independent JPEG Group.

Mica’s own code and documentation use the [MIT License](LICENSE). Keep the MIT notice and the applicable third-party notices when redistributing Mica. For AI-assisted development, research references, model hashes and training artwork credits, see [Provenance](docs/PROVENANCE.md).

Mica 自有代码和文档采用 [MIT 许可证](LICENSE)。再分发时请保留 MIT 声明及适用的第三方声明。有关 AI 辅助开发、研究文献、模型哈希和训练作品署名，参见[来源记录](docs/PROVENANCE.md)。

## Linked libraries · 链接库

The table lists the upstream versions observed on the local macOS validation host. The first macOS CI build used libjpeg-turbo 3.2.1, libpng 1.6.59, WebP 1.6.0 and Zstandard 1.6.0. For each download, see the versions and actual license texts in `THIRD-PARTY.txt` and the corresponding [release build log](https://github.com/TianQijia/Mica/actions/workflows/release.yml). The build pins zlib-ng 2.2.4 and verifies the source archive’s SHA-256. The build scripts link these libraries without applying Mica patches to their source. Each library retains its own terms.

下表列出 本地 macOS 验证环境中核对的上游版本。首次 macOS 云端构建使用 libjpeg-turbo 3.2.1、libpng 1.6.59、WebP 1.6.0 和 Zstandard 1.6.0。各下载包的实际版本和声明见包内 `THIRD-PARTY.txt` 及相应的[发布构建日志](https://github.com/TianQijia/Mica/actions/workflows/release.yml)。脚本固定 zlib-ng 2.2.4 并校验源码包的 SHA-256。Mica 构建脚本直接链接这些库，未对库源码另打补丁。各库沿用原许可。

| Library · 库 | Where used · 用途 | Upstream notices · 上游声明 |
|---|---|---|
| libjpeg-turbo 3.1.4.1 | Studio / `shc`, native SHC library / 原生 SHC 库, Archive / `shpack` via `libshc.a` | [IJG and Modified BSD](https://github.com/libjpeg-turbo/libjpeg-turbo/blob/3.1.4.1/LICENSE.md) · [Local 3.1.4.1 snapshot / 本机构建版本声明](src/decoder/THIRD-PARTY.txt) |
| libpng 1.6.53 | Studio / `shc`, Archive / `shpack` | [PNG Reference Library License](https://github.com/pnggroup/libpng/blob/v1.6.53/LICENSE) |
| WebP 1.6.0 | Studio / `shc` (`libwebpdecoder`), Archive / `shpack` (`libwebp`, `libsharpyuv`) | [BSD 3-Clause](https://github.com/webmproject/libwebp/blob/v1.6.0/COPYING) · [Patent grant / 专利授权](https://github.com/webmproject/libwebp/blob/v1.6.0/PATENTS) |
| Zstandard 1.5.7 | Archive / `shpack` | [BSD 3-Clause](https://github.com/facebook/zstd/blob/v1.5.7/LICENSE) |
| zlib-ng 2.2.4 | Archive / `shpack` · PNG reconstruction / PNG 重建 | [zlib-ng license](https://github.com/zlib-ng/zlib-ng/blob/2.2.4/LICENSE.md) |
| System zlib · 系统 zlib | Studio / `shc`, native SHC decoder / 原生 SHC 解码器, Archive / `shpack` | [zlib license](https://zlib.net/zlib_license.html) |

The macOS builds use system zlib and Apple system APIs, including AppKit, Core Graphics, Image I/O, CommonCrypto and optionally Metal for archive compression. The operating system supplies these components. To check the static libraries used by a specific build, review the [Studio](src/image/build-mac.sh), [native decoder](src/decoder/build-mac.sh), [Archive](src/archive/build.sh) and [zlib-ng](src/archive/build-zng.sh) scripts. `otool -L` reports dynamic dependencies only.

macOS 构建还使用系统提供的 zlib、AppKit、Core Graphics、Image I/O、CommonCrypto 等组件，归档压缩可选用 Metal。核对静态链接项时请查看上方链接的 Studio、原生解码库、Archive 和 zlib-ng 构建脚本。`otool -L` 仅显示动态依赖。

## Distribution files · 发行包文件

Starting with Mica 1.0.1, both applications include `LICENSE.txt`, `THIRD-PARTY.txt` and `PROVENANCE.md` under `Contents/Resources/`. The [packaging script](scripts/bundle-notices.sh) includes the notices from the installed libraries and the [system zlib credit](src/decoder/ZLIB-LICENSE.txt) before signing. The CLI ZIP includes the three shared files beside the executables, using Archive’s combined notices. The PKG preserves both application bundles.

从 Mica 1.0.1 起，两个应用的 `Contents/Resources/` 均带有 `LICENSE.txt`、`THIRD-PARTY.txt` 和 `PROVENANCE.md`。[打包脚本](scripts/bundle-notices.sh)在签名前汇总实际安装的库声明及[系统 zlib 署名](src/decoder/ZLIB-LICENSE.txt)。独立 CLI 压缩包把三份公共文件放在程序旁，采用 Archive 的合并声明。PKG 保留两个应用内的全部声明。
