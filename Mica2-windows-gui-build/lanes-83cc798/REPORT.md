# Windows Mica Viewer 合并后验收

提交 83cc7984aec3a8f3b26a3437488482b255e10881，基线 488f6af507e325676be90cff7abd5c45cb4a1a5a。独立源快照文件数 774，变更文件 26 个。包括 Windows Viewer 及其测试、CMake 和 Windows 构建脚本。

本地从整份合并提交重新构建，使用 Windows 11 隔离桌面启动原生程序。x86 在 WoW64 下运行。CPU 和 CUDA 使用同一台主机，CUDA 为 NVIDIA GeForce RTX 5060。未重跑全量 QOI 或私人壁纸。

| 构建 | 窗口 | 截图 | CLI | Catalog / Surface | 标准档 B | 快速档 B | 独立计时更新 |
|---|---:|---:|---|---|---:|---:|---:|
| x64 CPU | 12 | 75 | 通过 | 通过 | 7,689,468 | 7,852,317 | 13 |
| x64 CUDA | 12 | 81 | 通过 | 通过 | 8,012,667 | 13,893,214 | 12 |
| x86 CPU | 12 | 27 | 通过 | 通过 | — | — | — |

截图数包含窗口回归以及单独的档位和计时测试。x86 只跑常规窗口与 CLI 回归。两套 x64 用 13 张合成 PNG、6 jobs 对照。GUI 和 CLI 在各自后端及相同档位下压缩字节相同，双向校验、提取和逐项核对均通过。计时专项在进度为 26% 且计数和阶段未变时，观察到表列次数的已用时间更新。

档位及进度明细 · 各版本哈希 · 界面截图 · CLI 记录

[PR #29](https://github.com/TianQijia/Mica/pull/29) · [Test Mica](https://github.com/TianQijia/Mica/actions/runs/53161936502) · [跨平台互读及构建](https://github.com/TianQijia/Mica/actions/runs/53161936386)
