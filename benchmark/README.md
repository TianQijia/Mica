# QOI benchmark · 历次实测

[Run on GitHub · 云端运行](https://github.com/TianQijia/Mica/actions/workflows/build.yml) · [Reproduce a run · 复测指南](../docs/BENCHMARK.md) · [Mica](../README.md) · [中文首页](../README.zh-CN.md)

**[Windows 与 Mac 基准合表 · Side-by-side results](summary.md)** · **[CSV](summary.csv)** · [Windows 菜单评分](2026-12-30-windows-x64-rtx5060/menu.md) · [Mac 菜单评分](2026-12-30-macos-m4/menu.md)

The combined table aligns sizes, savings, times and menu scores. Full runs, 13-image samples, whole-file archives and cloud measurements are separate. 合表按方案并列两端实测，空白表示该组没有完整结果。另见[首轮全量与 716 张透明图对照](2026-12-30-comparison.md)。

| Date · 日期 | System · 平台 | Reports · 报告 | Data · 数据 |
|---|---|---|---|
| 2027-01-01 | Windows x64 RTX 5060 CUDA + macOS arm64 M4 Metal | [Mixed second-generation GSA · 图像与文档混合归档](2027-01-01-cross-platform-mixed-gpu/) | 55-file matched manifest; native GPU/CPU scheduling, three runs per profile |
| 2026-12-31 | macOS arm64 · Apple M4 · Metal | [中文](2026-12-31-macos-m4-metal/README.zh-CN.md) · [English](2026-12-31-macos-m4-metal/) · [复测](2026-12-31-macos-m4-metal/method.md) | [Metal 与 CUDA](2026-12-31-macos-m4-metal/comparison.csv) · [单图](2026-12-31-macos-m4-metal/images.csv) · [归档](2026-12-31-macos-m4-metal/archive.csv) · [逐次启动](2026-12-31-macos-m4-metal/cold-start.csv) |
| 2026-12-31 | Windows x64 · RTX 5060 | [NVIDIA CLI 预览版 · 同进程、冷启动与归档](2026-12-31-windows-x64-cuda/) | [分组](2026-12-31-windows-x64-cuda/images.csv) · [归档](2026-12-31-windows-x64-cuda/archive.csv) · [冷启动](2026-12-31-windows-x64-cuda/cold-start.csv) |
| 2026-12-30 | Windows x64 · CPU | [SPD1、FUS1、JXL1 与 WBP1 补测](2026-12-30-windows-x64-menu/) | [Images](2026-12-30-windows-x64-menu/images.csv) · [Groups](2026-12-30-windows-x64-menu/groups.csv) |
| 2026-12-30 | Windows x64 · Core Ultra 7 265 · RTX 5060 | [中文](2026-12-30-windows-x64-rtx5060/README.zh-CN.md) · [English](2026-12-30-windows-x64-rtx5060/) · [Method](2026-12-30-windows-x64-rtx5060/method.md) | [Images](2026-12-30-windows-x64-rtx5060/images.csv) · [Groups](2026-12-30-windows-x64-rtx5060/groups.csv) · [Archive](2026-12-30-windows-x64-rtx5060/archive.csv) |
| 2026-12-30 | Windows x64 · CPU · NVIDIA · Intel | [同机对照](2026-12-30-windows-gpu/README.zh-CN.md) · [Paired GPU tests](2026-12-30-windows-gpu/) | [Per image](2026-12-30-windows-gpu/per-image.csv) · [RTX 5060](2026-12-30-windows-gpu/nvidia.csv) · [Intel](2026-12-30-windows-gpu/intel.csv) |
| 2026-12-30 | macOS arm64 · Apple M4 · 32 GiB | [中文](2026-12-30-macos-m4/README.zh-CN.md) · [English](2026-12-30-macos-m4/) · [Method](2026-12-30-macos-m4/method.md) | [Images](2026-12-30-macos-m4/images.csv) · [Groups](2026-12-30-macos-m4/groups.csv) · [Archive](2026-12-30-macos-m4/archive.csv) |
| 2026-12-30 | GitHub Actions · 13 PNGs · CPU | [Archive 1.6 · 21 档无损](2026-12-30-github-actions-sample-03/) · [Run](https://github.com/TianQijia/Mica/actions/runs/52735598664) | [Windows x64](2026-12-30-github-actions-sample-03/windows/SUMMARY.md) · [macOS arm64](2026-12-30-github-actions-sample-03/macos/SUMMARY.md) |
| 2026-12-30 | GitHub Actions · 13 PNGs · CPU | [SPD1 + FUS1 · 云端复测](2026-12-30-github-actions-sample-02/) · [Run](https://github.com/TianQijia/Mica/actions/runs/52731484349) | [Windows x64](2026-12-30-github-actions-sample-02/windows/SUMMARY.md) · [macOS arm64](2026-12-30-github-actions-sample-02/macos/SUMMARY.md) |
| 2026-12-30 | GitHub Actions · 13 PNGs · CPU | [Sample · 云端抽样](2026-12-30-github-actions-sample/) · [Run](https://github.com/TianQijia/Mica/actions/runs/52722706867) | [Windows x64](2026-12-30-github-actions-sample/windows/SUMMARY.md) · [macOS arm64](2026-12-30-github-actions-sample/macos/SUMMARY.md) |

[M4 · 13 张三档归档和 25 项单图抽样](2026-12-30-macos-m4-menu/) · [M4 · 1.6 开发版全量归档诊断](2026-12-30-macos-m4-archive-preview/)

## Reading the results · 如何阅读

- **Images · 单图**　In the original full runs, 14 lossless modes restore the decoded pixels of 2,843 PNGs, including hidden RGB. The 2,127 fully opaque images also have a separate lossy JPEG q75 comparison. 首轮全量测试的 14 档无损结果均包含 716 张透明图，JPEG 有损对照仅使用 2,127 张不透明图。
- **Archive · 归档**　Each mode creates one archive and restores every source file, including metadata. The benchmark verifies each path and SHA-256. 每档生成一份完整归档，解包后逐文件核对路径和字节，不可直接与只还原像素的单图体积比较。
- **Timing · 计时**　Single-image tests time in-memory operations. Archive times include process startup and disk I/O. Each report states the run count and hardware. 单图测内存中的编解码，归档计入程序启动和文件读写。单轮结果仅代表记录中的软硬件和运行条件。

## Adding a run · 新增记录

Create one `YYYY-MM-DD-platform-hardware/` directory per run. Add a suffix for repeats, keep previous results intact and link the new directory above. Record the source revision, environment, corpus and manifest hashes, commands and any skipped or failed cases in `method.md`. Keep the source corpus and large per-trial logs outside Git.

每轮独立建目录，重测加后缀，保留以前的数据。中英文报告分别用 `README.zh-CN.md` 和 `README.md`。在 `method.md` 记录代码版本、环境、输入包与清单摘要、命令和例外情况。提交单图、分组、归档三份汇总 CSV，原始图片和逐次日志保留在本地。
