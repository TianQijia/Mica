# QOI · GitHub Actions · 2026-12-30

[All runs · 全部实测](../) · [Run 52722706867](https://github.com/TianQijia/Mica/actions/runs/52722706867) · [Source · 源码](https://github.com/TianQijia/Mica/tree/cfd2377f37e6a2eb8fa96e8da48541a1b53768e0) · [Reproduce · 复测](../../docs/BENCHMARK.md)

**Sample · 13 PNGs · CPU only.** A manual run of Build Mica with `benchmark=sample` and `platform=both` measured one image per group. It verifies the download, builds, round trips, summary and downloadable results on both hosted platforms. The sample covers about 1% of the full corpus by pixels. One long web screenshot accounts for 60% of its pixels. Use the full runs for corpus-wide conclusions.

**云端抽样，共 13 张，只测 CPU。** 在 Build Mica 手动选择 `sample` 和 `both`，每组按路径排序取第一张合格图片。验证了两端下载、构建、实测、回读和报告导出。样本仅占完整基准约 1% 的像素，其中一张网页长截图就占约 60%。全量压缩效果请看目录中的本机全量记录。

| System · 系统 | Processor · 处理器 | Reports · 报告 | Data · 数据 |
|---|---|---|---|
| Windows x64 · 10.0.26100 | Intel Xeon Platinum 8573C · 4 logical cores · 16 GiB | [Summary](windows/SUMMARY.md) · [Build hashes](windows/jobs.json) | [Images](windows/images.csv) · [Groups](windows/groups.csv) · [Archive](windows/archive.csv) |
| macOS arm64 · 26.7.3 | Apple M1 (Virtual) · 3 logical cores · 7 GiB | [Summary](macos/SUMMARY.md) · [Build hashes](macos/jobs.json) | [Images](macos/images.csv) · [Groups](macos/groups.csv) · [Archive](macos/archive.csv) |

The two machines used Python 3.12.10 and Pillow 11.3.0. One pass, no per-image warm-up. All 143 lossless trials per platform checked the original pixel values including transparent RGB. The remaining nine measurements used lossy JPEG on opaque images. Each archive mode restored 13 original files with matching paths and SHA-256. The archive settings were five jobs, a 60-second extra trial budget and `--cpu`.

两端共用清单，原始 PNG 为 13,280,833 字节、13,303,577 像素。每端单轮实测，无逐图预热。11 档无损编码 × 13 张共 143 次像素校验全部通过，含透明位置的 RGB。9 张不透明图片另测有损 JPEG。归档使用 5 个并行任务，极致优化的额外试压预算为 60 秒，三档均完整还原 13 个文件。

- Input manifest · 输入清单 SHA-256　`765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`
- Windows report ZIP · 报告 SHA-256　`2a7437a238f31902e1a0894fc91554318edfcc67caae809add2e5aa44862801e`
- macOS report ZIP · 报告 SHA-256　`392dcdb9c13bb5a8236ed366958359176c8738ab09d724bbf7d1ac5d4f47c2fa`
