# Mica 2.0.0 主线发行复核

**本轮预演通过。** 截至 2027-01-02 04:06:21 UTC，远端 main 仍为 [`c6c856cda95c55f4b47c9db18624b7661254d775`](https://github.com/TianQijia/Mica/commit/c6c856cda95c55f4b47c9db18624b7661254d775)。未发现 `v2.0.0` 标签及同名 GitHub Release。未创建标签，未公开发布。正式标签推送会重新构建，请仅使用正式运行内的校验清单。

[合并记录](https://github.com/TianQijia/Mica/pull/33) · 主线与候选、CI 和远端复查 · 预演包 · 八项校验清单 · 双语发行说明

## 源码与工作流

候选 `17458f832daa33e8c98e3d02af2efa6babb04429` 是合并提交的第二个父提交。两者本地与 GitHub 树对象均为 `d639c5493e642fb16354b7b69a536a1a10b9bac0`，递归列表的 801 项完全一致，Git diff 为空。两份 VERSION 均为 `2.0.0`。使用 main 源码快照执行 10 项发行测试 和 4 份工作流静态检查，全部通过。

| 运行 | 事件 | 成功任务 | 按配置跳过 |
|---|---|---:|---|
| [Release Mica](https://github.com/TianQijia/Mica/actions/runs/53244590385) | workflow_dispatch | 6 | QOI 采样, QOI 汇总, publish |
| [Test Mica](https://github.com/TianQijia/Mica/actions/runs/53244465532) | push | 2 | Windows x64 CUDA package, QOI 采样, QOI 汇总 |
| [GSC1 GSA1 cross-platform CPU and Linux CUDA build](https://github.com/TianQijia/Mica/actions/runs/53244465504) | push | 7 | 无 |

[正式工作流](https://github.com/TianQijia/Mica/blob/c6c856cda95c55f4b47c9db18624b7661254d775/.github/workflows/release.yml) 在手动预演中汇总产物，跳过 publish。常规 main CI 跳过的 Windows CUDA 打包已在本轮预演中成功。标签运行须通过版本匹配，发布前校验远端 main、标签解引用后的提交与运行 SHA 一致，复核清单并拒绝覆盖已有 Release。标签专属步骤本轮未执行。

## 本轮八项资产

从五组原始构建产物按主线汇总脚本重新生成，在本地核对八包、清单和双语说明，十项均与本轮 Actions 汇总产物逐字节相同。六份 Actions 外层压缩包分别核对运行号、主线 SHA、大小和 GitHub 摘要。

重新汇总记录 · 包内检查 · GNU 严格校验 · 产物详情 · 任务状态

| 预演文件 | 字节 | SHA-256 |
|---|---:|---|
| Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz | 13,116,444 | `c1816210307e8ed5ba23877a8b7f783abd4df4cf12b6ab8ef380294c71f49296` |
| Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz | 19,949,060 | `366b43a0c6df4312afe62101041d010957ee1cb3194e108496193d963e142ba5` |
| Mica-2.0.0-Windows-x64-CUDA.zip | 29,598,994 | `0364b4afc80621dc2dd9c8a049a95c1b26337ae6c37302e5dc39c6bd52ba34ba` |
| Mica-2.0.0-Windows-x64.zip | 20,928,041 | `6f4544ab89103a96e62b1440313bf23b01fe00b64dded9ada1da654ceb266fc8` |
| Mica-2.0.0-Windows-x86.zip | 19,951,099 | `d0615be17dd119fa6d2d22e9e6914d2229a2975dfe57a53cda7c604d82f5e91d` |
| Mica-2.0.0-macOS-arm64.pkg | 7,815,459 | `9f2b41b0bd829ef366546f89408944baedc7a700de62f1a71ab0a365d9ee7917` |
| Mica-2.0.0-macOS-arm64.zip | 7,801,838 | `971d4f1bb36d34465e8b08fdcc8f95150982d1d16ca463a8ed467d35d258a3ea` |
| Mica-CLI-2.0.0-macOS-arm64.zip | 9,118,216 | `d6f07115a4eeead80f51b29d54d928540b37604d2de9ec81fd586d310df1ddc7` |

八项清单本身的 SHA-256 为 `32e8c7fe5051267682122019804baf23b0016101974fb78eaed3c63008b603b6`。外层预演 ZIP 共 128,286,221 字节，SHA-256 为 `420a976e67b1801c081102356bbd4dd4d2c5e12ab6c04b2e10b6ced4eeef6f5c`。NOTES.md 用于发行正文。正式公开下载计划为八个包和一份 SHA256SUMS.txt。

## 与合并前候选比较

[八包独立比较](comparison.json) 中，8 个整包的摘要与合并前候选不同。Windows 和 Linux 共有 27 个程序与动态库，[逐节比较](binary-comparison.json) 中 27/27 个 .text 代码段相同。排除 libjpeg-turbo 的编译日期字符串及 ELF GNU Build ID 后，27/27 个文件的字节相同。Mac 应用和 CLI 解包后的文件摘要与候选一致。本轮清单由主线新产物计算。

## 实际试用和边界

- Windows 10 1903 及以上或 Windows 11。x86 要求 SSE2，CUDA 仅 x64。在 Windows 11 上实测三个 Windows 包，x86 通过 WoW64 运行，x64 CUDA 使用 RTX 5060。旧版 GUI 和解码 SDK 通过。标准和快速两档分别用 CLI、Viewer 打包、校验与还原。各包同档的 CLI 和 Viewer 归档完全相同，12 份还原目录与原件一致。原件树 SHA-256 为 `c99fb3652b6363ec6f4254e20c506fc21a700ff1b52c360f8786ee066a19cf86`。Windows-x64 · Windows-x64-CUDA · Windows-x86
- Linux 包仅提供 x86-64 CLI，面向 Ubuntu 24.04，动态依赖含 OpenSSL 3 和 ICU 74。在 [WSL2 ext4](linux-smoke/SUMMARY.md) 用 SPD2 CPU 和 RTX 5060 实测两个发行包，GSA 和 GSC 打包、校验与解包共 12 次操作成功，原件精确。CUDA 需要兼容的 NVIDIA 驱动，无需单独安装 Toolkit。未验证裸机 Linux。
- **本机 WSL 挂载限制**　使用 /mnt/c 作输出时，9p 文件系统探测 对不存在的目标返回 EINVAL，缺少程序用于防止覆盖的 [原子改名操作](https://github.com/TianQijia/Mica/blob/c6c856cda95c55f4b47c9db18624b7661254d775/src/engine/common/file_io.hpp#L51-L55)。首次输出失败记录 已保留。WSL 使用原生 ext4 目录输出，直接写入 Windows 盘可用 Windows 版。
- macOS 26 及以上，Apple 芯片。原生构建测试来自本轮 arm64 CI，本机仅解包复核。应用 ZIP 与 PKG 载荷的 8 个文件 一致，内嵌命令与独立 CLI 的 SHA-256 均为 `69134afa47a578a8c1cd7d0be942ca5b942449912e39e77a853911e51692abe9`。本轮没有在用户 Mac 上安装或手动复测。
- Windows 程序与 Mac PKG 未签名，Mac 应用和 CLI 采用临时签名，未经 Apple 公证。#31、#32 仍延期，发行说明已注明大图超出预算时可原样保存。未重跑全量 QOI 或私人数据集，未改动源码。
