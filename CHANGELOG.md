# Release history · 版本记录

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
