# QOI benchmark · 历次实测

[Run on GitHub · 云端运行](https://github.com/TianQijia/Mica/actions/workflows/build.yml) · [Reproduce a run · 复测指南](../docs/BENCHMARK.md) · [Mica](../README.md) · [中文首页](../README.zh-CN.md)

| Date · 日期 | System · 平台 | Reports · 报告 | Data · 数据 |
|---|---|---|---|
| 2026-12-30 | macOS arm64 · Apple M4 · 32 GiB | [中文](2026-12-30-macos-m4/README.zh-CN.md) · [English](2026-12-30-macos-m4/) · [Method](2026-12-30-macos-m4/method.md) | [Images](2026-12-30-macos-m4/images.csv) · [Groups](2026-12-30-macos-m4/groups.csv) · [Archive](2026-12-30-macos-m4/archive.csv) |
| 2026-12-30 | GitHub Actions · 13 PNGs · CPU | [Sample · 云端抽样](2026-12-30-github-actions-sample/) · [Run](https://github.com/TianQijia/Mica/actions/runs/52722706867) | [Windows x64](2026-12-30-github-actions-sample/windows/SUMMARY.md) · [macOS arm64](2026-12-30-github-actions-sample/macos/SUMMARY.md) |

[Mac 菜单参考分 · 19 项全量与 6 项抽样](2026-12-30-macos-m4/menu.md) · [新版三档抽样 · 归档与 25 项单图](2026-12-30-macos-m4-menu/)

## Reading the results · 如何阅读

- **Images · 单图**　In the 1.1.0 report, 14 lossless modes restore the decoded pixels of 2,843 PNGs, including hidden RGB. The 2,127 fully opaque images also have a separate lossy JPEG q75 comparison. 三种口径分别是全部图片的无损结果、不透明子集的无损结果、同一子集的有损 JPEG 参考值。
- **Archive · 归档**　Each mode creates one archive and restores every source file, including metadata. The benchmark verifies each path and SHA-256. 每档生成一份完整归档，解包后逐文件核对路径和字节，不可直接与只还原像素的单图体积比较。
- **Timing · 计时**　Single-image tests time in-memory operations. Archive times include process startup and disk I/O. Each report states the run count and hardware. 单图测内存中的编解码，归档计入程序启动和文件读写。单轮结果仅代表记录中的软硬件和运行条件。

## Adding a run · 新增记录

Create one `YYYY-MM-DD-platform-hardware/` directory per run. Add a suffix for repeats, keep previous results intact and link the new directory above. Record the source revision, environment, corpus and manifest hashes, commands and any skipped or failed cases in `method.md`. Keep the source corpus and large per-trial logs outside Git.

每轮独立建目录，重测加后缀，保留以前的数据。中英文报告分别用 `README.zh-CN.md` 和 `README.md`。在 `method.md` 记录代码版本、环境、输入包与清单摘要、命令和例外情况。提交单图、分组、归档三份汇总 CSV，原始图片和逐次日志保留在本地。
