# Windows Mica Viewer 合并后验收

提交 189e98964c3e6cbbafe6b858bbfcec0d50b63e7c，基线 df3f4cbad3390deac5f60d0bcb81f3ab71f1c2f5。独立源快照文件数 796，变更文件 26 个。包括 Windows Viewer 及其测试、CMake 和 Windows 构建脚本。

本地从整份合并提交重新构建，使用 Windows 11 隔离桌面启动原生程序。x86 在 WoW64 下运行。CPU 和 CUDA 使用同一台主机，CUDA 为 NVIDIA GeForce RTX 5060。未重跑全量 QOI 或私人壁纸。

| 构建 | 窗口 | 截图 | CLI | Catalog / Surface | 标准档 B | 快速档 B | 独立计时更新 |
|---|---:|---:|---|---|---:|---:|---:|
| x64 CPU | 12 | 78 | 通过 | 通过 | 7,689,468 | 7,852,317 | 14 |
| x64 CUDA | 12 | 83 | 通过 | 通过 | 8,012,667 | 13,893,214 | 14 |
| x86 CPU | 12 | 27 | 通过 | 通过 | — | — | — |

对比 #28 合并前的 83cc798，当前 189e989 只引入 22 个 macOS 界面和测试文件。三个构建共 18 个程序逐一核对 SHA-256，结果完全一致。逐程序哈希

截图数包含窗口回归以及单独的档位和计时测试。x86 只跑常规窗口与 CLI 回归。两套 x64 用 13 张合成 PNG、6 jobs 对照。GUI 和 CLI 在各自后端及相同档位下压缩字节相同，双向校验、提取和逐项核对均通过。计时专项在进度为 26% 且计数和阶段未变时，观察到表列次数的已用时间更新。

档位及进度明细 · 各版本哈希 · 界面截图 · CLI 记录

[PR #29](https://github.com/TianQijia/Mica/pull/29) · [Test Mica](https://github.com/TianQijia/Mica/actions/runs/53164931195) · [跨平台互读及构建](https://github.com/TianQijia/Mica/actions/runs/53164931213)

## CI 结果

两套工作流均成功。10 项通过，2 项可选 QOI 跳过。第一次 Windows x86 任务的旧 Studio 文件选择器等待超时，Viewer 专项当次通过。相同提交未改源码或超时设置，本地旧 GUI 测试 x86 三轮、x64 一轮均通过。只重试失败的 Windows 任务后成功。PR 验收状态 · Windows 与 macOS · 跨平台
