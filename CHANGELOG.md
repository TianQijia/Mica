# Release history · 版本记录

## v1.0.1

**macOS 26+ · Apple silicon · Studio 1.4 · Archive 1.3 · C ABI 1.2**

- Mica’s own source code now uses the [MIT License](https://github.com/TianQijia/Mica/blob/v1.0.1/LICENSE). Both apps, the installer and the CLI ZIP include the license, third-party notices and [provenance notes](https://github.com/TianQijia/Mica/blob/v1.0.1/docs/PROVENANCE.md).
- Added bilingual contributor, build, test, benchmark, security and release guides. Pull requests now run a macOS build, round trips and packaging checks. Version tags run the same checks before publication.
- No codec or file format changes. Apps and tools use ad hoc signatures. The PKG is unsigned. This release has no Apple notarization.

[Install the GUI or CLI](https://github.com/TianQijia/Mica/blob/v1.0.1/README.md) · [Library credits](https://github.com/TianQijia/Mica/blob/v1.0.1/THIRD-PARTY.md)

- Mica 自有源码采用 [MIT 许可证](https://github.com/TianQijia/Mica/blob/v1.0.1/LICENSE)。两个应用、安装包和命令行 ZIP 均附带许可、第三方声明及[来源记录](https://github.com/TianQijia/Mica/blob/v1.0.1/docs/PROVENANCE.md)。
- 补齐中英文贡献、构建、测试、性能评测、安全和发布指南。PR 会自动构建、往返验证并检查打包结果。发布版本标签会先执行相同检查。
- 本次未改动编解码算法或文件格式。应用和命令行程序使用本机临时签名，PKG 未签名，此版本未经 Apple 公证。

[图形界面与命令行安装说明](https://github.com/TianQijia/Mica/blob/v1.0.1/README.zh-CN.md) · [第三方声明](https://github.com/TianQijia/Mica/blob/v1.0.1/THIRD-PARTY.md)

## v1.0.0

First public Mica release for Apple silicon Macs running macOS 26 or later. The suite and its components have separate version numbers.

- Mica Studio 1.4 handles lossless SHC compression, transparent pixels, folder navigation and PNG export.
- Mica Archive 1.3 supports byte-exact SHPACK archives, selective extraction, optimization, and nested packages.
- Both tools have a standalone command-line build and a shared memory budget for large images. The native decoder exposes a version 1.2 C ABI.
- Downloads include a combined GUI installer, per-app ZIPs, a standalone CLI ZIP and SHA-256 checksums. Apps have ad hoc signatures. The installer is unsigned. This build has no Apple notarization.

Mica 首次公开发行，面向 macOS 26 或以上的 Apple 芯片 Mac。套件与子工具分别编号。

- Mica Studio 1.4 支持 SHC 无损压缩、透明像素、同目录浏览和还原 PNG。
- Mica Archive 1.3 支持逐字节还原、单项提取、旧包优化和嵌套归档。
- 两款工具均提供独立命令行版本，共用大图内存预算。原生解码库提供 1.2 版 C 接口。
- 下载包含双应用 PKG、每个应用的 ZIP、独立 CLI ZIP 及 SHA-256 校验文件。应用采用本机临时签名，安装器未签名，此版本未经 Apple 公证。
