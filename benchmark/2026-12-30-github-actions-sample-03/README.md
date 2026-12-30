# GitHub Actions · Archive 1.6 · 2026-12-30

[Run index · 实测目录](../) · [Run 52735598664](https://github.com/TianQijia/Mica/actions/runs/52735598664) · [Source · 代码](https://github.com/TianQijia/Mica/tree/f530f10bed7ffc2d8a35951b2a48e0f102a33558) · [Reproduce · 复测](../../docs/BENCHMARK.md)

A manual Build Mica run with `benchmark=sample` and `platform=both` measured one PNG from each of 13 groups. Each runner performed **21 × 13 lossless round trips** including hidden RGB, plus nine lossy JPEG trials on opaque inputs. Archive 1.6 restored 13 original files per preset. Paths and SHA-256 values matched.

本次为 CPU 抽样，每组按路径取第一张合格 PNG，含 4 张透明图。每端完成 **282 次单图测试**，含 21 档无损和 9 次有损 JPEG 对照。归档三档均通过逐文件校验。样本中一张网页长截图约占六成像素，不能据此预测全量成绩。

| System · 系统 | Processor · 处理器 | Reports · 报告 | Data · 数据 |
|---|---|---|---|
| Windows x64 · 10.0.26100 | AMD EPYC 7763 64-Core Processor · 4 logical cores · 16 GiB | [Summary](windows/SUMMARY.md) · [Build hashes](windows/jobs.json) | [Images](windows/images.csv) · [Groups](windows/groups.csv) · [Archive](windows/archive.csv) |
| macOS arm64 · 26.7.3 | Apple M1 (Virtual) · 3 logical cores · 7 GiB | [Summary](macos/SUMMARY.md) · [Build hashes](macos/jobs.json) | [Images](macos/images.csv) · [Groups](macos/groups.csv) · [Archive](macos/archive.csv) |

## SPD1 and FUS1 · 同组对照

| System · 系统 | Mode · 档位 | Bytes · 字节 | Encode ms · 平均编码 | Decode ms · 平均解码 |
|---|---|---:|---:|---:|
| Windows x64 | SPD1 | 6,353,739 | 80.303 | 68.372 |
| Windows x64 | FUS1 | 6,362,102 | 117.084 | 73.068 |
| macOS arm64 | SPD1 | 6,353,739 | 56.296 | 51.006 |
| macOS arm64 | FUS1 | 6,362,102 | 82.401 | 56.276 |

One pass, no warm-up, Pillow 11.3.0. Both runners used 13,280,833 bytes of PNG input containing 13,303,577 pixels. The archive used five jobs and a 60-second budget for extra trials in Maximum.

单轮，无逐图预热。云端两台机器的处理器和并发资源不同。归档程序使用 5 个并行任务，最高档的额外试压预算为 60 秒。

- Input manifest · 输入清单 SHA-256　`765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`
- Windows report ZIP · 报告 SHA-256　`2cecf80e9bc935794ac21e7504ba086d2f305002294863d8b556fe254e28e408`
- macOS report ZIP · 报告 SHA-256　`21498f895ab26052687c2aa6d1ac2a52cb4ac5241df66b9dc4c8975918d60241`
