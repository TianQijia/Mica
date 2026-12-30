# GitHub Actions · SPD1 and FUS1 · 2026-12-30

[Run index · 实测目录](../) · [Run 52731484349](https://github.com/TianQijia/Mica/actions/runs/52731484349) · [Source · 代码](https://github.com/TianQijia/Mica/tree/12dc1b8f96e26757eecfc9cac6bed9262ae54623) · [Reproduce · 复测](../../docs/BENCHMARK.md)

A manual Build Mica run with `benchmark=sample` and `platform=both` measured one PNG from each of 13 groups. Each runner performed **13 × 13 lossless round trips** including hidden RGB, plus nine lossy JPEG trials on opaque inputs. Archive 1.5 restored 13 original files per preset. Paths and SHA-256 values matched.

本次为 CPU 抽样，每组按路径取第一张合格 PNG，含 4 张透明图。每端完成 **178 次单图测试**，含 13 档无损和 9 次有损 JPEG 对照。归档三档均通过逐文件校验。样本中一张网页长截图约占六成像素，不能据此预测全量成绩。

| System · 系统 | Processor · 处理器 | Reports · 报告 | Data · 数据 |
|---|---|---|---|
| Windows x64 · 10.0.26100 | AMD EPYC 7763 64-Core Processor · 4 logical cores · 16 GiB | [Summary](windows/SUMMARY.md) · [Build hashes](windows/jobs.json) | [Images](windows/images.csv) · [Groups](windows/groups.csv) · [Archive](windows/archive.csv) |
| macOS arm64 · 26.7.3 | Apple M1 (Virtual) · 3 logical cores · 7 GiB | [Summary](macos/SUMMARY.md) · [Build hashes](macos/jobs.json) | [Images](macos/images.csv) · [Groups](macos/groups.csv) · [Archive](macos/archive.csv) |

## SPD1 and FUS1 · 同组对照

| System · 系统 | Mode · 档位 | Bytes · 字节 | Encode ms · 平均编码 | Decode ms · 平均解码 |
|---|---|---:|---:|---:|
| Windows x64 | SPD1 | 6,353,739 | 84.972 | 71.121 |
| Windows x64 | FUS1 | 6,362,102 | 121.132 | 74.446 |
| macOS arm64 | SPD1 | 6,353,739 | 94.362 | 73.160 |
| macOS arm64 | FUS1 | 6,362,102 | 128.318 | 69.602 |

One pass, no warm-up, Pillow 11.3.0. Both runners used 13,280,833 bytes of PNG input containing 13,303,577 pixels. The archive used five jobs and a 60-second budget for extra trials in Maximum.

单轮，无逐图预热。云端两台机器的处理器和并发资源不同。归档程序使用 5 个并行任务，最高档的额外试压预算为 60 秒。

- Input manifest · 输入清单 SHA-256　`765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`
- Windows report ZIP · 报告 SHA-256　`89a0564830523cdc3683cfafea5fa50107a299eb7fded886df4a890f5f70517a`
- macOS report ZIP · 报告 SHA-256　`785ef878fe2bb154580adf77d4cf3972edf3e25e96d375f24a7aef13e476b2d2`
