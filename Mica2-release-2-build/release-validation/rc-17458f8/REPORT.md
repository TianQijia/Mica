# Mica 2.0.0 发行候选验收

[发行 PR #33](https://github.com/TianQijia/Mica/pull/33) · 完整预演下载 · 统一校验清单 · 双语发行说明

当前候选为 `17458f832daa33e8c98e3d02af2efa6babb04429`，基线为 `90d4f504764de424c961c61e9e7b571912bc93c5`。通过常规合并保留了发行分支 `413f751` 与 Mac 包装 `e04049c` 的历史。GitHub PR 共 36 个发行相关文件，共用编解码器与 Windows Viewer 源码均无差异。

## 放行核对

| 检查 | 本轮结果 |
|---|---|
| [Test Mica](https://github.com/TianQijia/Mica/actions/runs/53170903484) | macOS、Windows x86／x64 和 Windows CUDA 均通过 |
| [跨平台任务](https://github.com/TianQijia/Mica/actions/runs/53170903533) | 三平台读写互操作、Linux CUDA 构建和无驱动启动检查通过 |
| [预演](https://github.com/TianQijia/Mica/actions/runs/53170844482) | 手动运行成功。五组构建、八包汇总和严格校验通过，publish 跳过 |
| 独立复核 | 从五组分平台产物重新生成八包、清单和说明，与云端输出十项逐字节相同 |
| PR 状态 | 10 项成功，2 项可选 QOI 跳过。未合并，自动合并关闭 |

## 预演产物与哈希

下列摘要只适用于本轮 CI 下载，不应沿用到合入后的正式产物。

| 文件 | 字节 | SHA-256 |
|---|---:|---|
| Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz | 13,116,459 | `bfc6af1e9918e56b4fdcc9c0d6f40cd6ce10212006ffcd04285b86d3ee7a7d6a` |
| Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz | 19,949,057 | `5c1e6ff773e8719baadf1ab5d37cf2c66082f38592f9abbb86a4ee1f52def026` |
| Mica-2.0.0-Windows-x64-CUDA.zip | 29,598,992 | `e3163145708ce914e27e1e9b5d89160fcd73a9240e918de8bd0fcaebd59abb1b` |
| Mica-2.0.0-Windows-x64.zip | 20,928,038 | `038148c1893b7bc1ffe214524eb20a1087b997dbad4821a5993f40f8473dfa7c` |
| Mica-2.0.0-Windows-x86.zip | 19,951,101 | `1a8979e14d06083cf7ac3ad279a96e2dc82644397cb8534e9ae589655a040bcb` |
| Mica-2.0.0-macOS-arm64.pkg | 7,815,438 | `25c99a1f541bedec4f33d57969f1772f8512dc69944a29459596a7988aedd0be` |
| Mica-2.0.0-macOS-arm64.zip | 7,801,838 | `ed9e27daefc1cdb2673579fc4e99f7877509b021838a5a9764b1eb10ffd3cbcf` |
| Mica-CLI-2.0.0-macOS-arm64.zip | 9,118,216 | `2dab79f97c09f45ff9170226390646aa7e2fd2cef4f6deb3dbe40f3a1038ae85` |

外层 Actions ZIP 有 128,286,209 字节，SHA-256 为 `0ee94264df774a609a4e63febea4e6554bca0ae420534937ae697e62e7352957`。内层 SHA256SUMS.txt 的 SHA-256 为 `30d278f26076079e50249989cde71006847dac5a264856d07507923a8a7ee4ee`。

## 平台依赖与实测

- Windows 支持 Windows 10 1903 及以上、Windows 11。x86 需要 SSE2，CUDA 仅 x64。实物在 Windows 11 上解压运行，32 位通过 WoW64 验证。三款应用与三个 CLI、同位宽 SDK、旧档、标准和快速两档均通过。RTX 5060 的 GUI 和 CLI 在相同配置下生成逐字节相同的归档。
- Linux 仅 x86-64 CLI，面向 Ubuntu 24.04，动态依赖包括 OpenSSL 3 和 ICU 74。WSL2 实测 CPU、隐藏 GPU、RTX 5060 原生 sm_120 和强制 PTX。八组旧档回读通过。六个 ELF 与本地包仅 GNU Build ID 和 GCC 版本标记有差异。逐节对比
- Mac 适用于 Apple 芯片和 macOS 26 及以上。已解读 PKG，安装有效载荷与应用 ZIP 的 8 个文件全部一致，内嵌 mica 与独立 CLI 的 SHA-256 同为 `69134afa47a578a8c1cd7d0be942ca5b942449912e39e77a853911e51692abe9`。Mac 会话使用同轮产物在 Apple M4 上验证了原生应用启动、CPU 与 Metal 的两个档位互读及进度终态。
- CUDA 需要兼容的 NVIDIA 驱动。其他六种 NVIDIA 架构仅核对编译和嵌入。未做裸机 Linux、独立物理无驱动主机或全量 QOI 验收。Windows 程序和 Mac 安装包未签名。Mac 程序本机临时签名完整性检查通过，未经公证，未验证 Gatekeeper 首次启动体验。
- #31 和 #32 已延期。发行说明包含 PNG 重建上限、内存预算影响及直接保存原件的行为。不包含私人图片和私人测试日志。

本轮只做发行候选验收。维护者单独确认合并后，需要在最新 main 的实际提交上再次核验，再单独确认版本标签及公开发布。
