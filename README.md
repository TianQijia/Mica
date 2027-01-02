# Mica 历史测试与发布验证

本分支保存 Mica 2.0 发布前后的 24 份报告和 313 份结果数据。每份报告对应当时的提交和测试环境。复查当前版本时，请先核对提交、设备、输入集及测试轮次。

- [正式发布复核](Mica2-release-2-build/release-validation/public-v2.0.0-53266263275/REPORT.md)记录发行包与校验结果。
- [QOI 全量测试](Mica-QOI-14/REPORT.md)和[并发复测](Mica-QOI-14/followup.md)覆盖 2,843 张 PNG。
- [本地数据集对照](Mica-Private-Verification/110-v1/report.md)与[汇总计时](Mica-Private-Verification/110-v1/timings.csv)记录 12 组结果。部分测试同时运行，跨版本仅比较大小和正确性。

## 归档范围

保留历史结论、失败记录、复测结果及相关表格。省略重复试跑、进度日志、构建文件、可执行程序和原始素材。报告中提及的外部附件可能未收录。本机路径已简化，私有链接和私人数据集指纹已移除。文中提及的分支状态以测试当时为准。

[SHA256SUMS](SHA256SUMS) 列出下列报告及配套数据的归档版本校验值。

## QOI 与本地数据集

- [Windows 本机壁纸归档对照](Mica-Private-Verification/110-v1/report.md) · 110-v1
- [Desktop concurrency and memory follow-up · aae6dc7](Mica-QOI-14/followup.md) · Mica-QOI-14
- [Mica 全量 QOI 测试](Mica-QOI-14/REPORT.md) · Mica-QOI-14

## 跨平台与编解码器

- [Mica 第四次提交的定向验证](Mica-7622c42-evidence/RESULT.md) · Mica-7622c42-evidence
- [Mica 7e22e2c · 同样本性能与资源记录](Mica-7e22e2c-evidence/PERFORMANCE.md) · Mica-7e22e2c-evidence
- [Mica 7e22e2c · Windows / Ubuntu 原生验证](Mica-7e22e2c-evidence/RESULT.md) · Mica-7e22e2c-evidence
- [Mica 第三次提交的本机验证](Mica-9a5632b-evidence/RESULT.md) · Mica-9a5632b-evidence
- [Mica 里程碑 B · Linux x86-64 CUDA](Mica-Linux-CUDA-state/RESULT.md) · Mica-Linux-CUDA-state
- [大图直存诊断](Mica2-parallel-verification-build/8k-463/REPORT.md) · 8k-463
- [固定提交的跨平台结果](Mica2-parallel-verification-build/evidence/0008685/matrix.md) · 0008685
- [Mica 2 统一测试集与平台实测](Mica2-parallel-verification-build/evidence/0008685/REPORT.md) · 0008685
- [Mica 463b65d 合成样本压缩与完整性复核](Mica2-parallel-verification-build/evidence/463b65d/REPORT.md) · 463b65d

## Viewer 与共享底层

- [Mica 2 共享底层验收](Mica2-viewer-core-build/evidence/REVIEW.md) · evidence
- [Mica Viewer Windows 端实测记录](Mica2-windows-gui-build/evidence/VERIFICATION.md) · evidence
- [Windows Mica Viewer 合并后验收](Mica2-windows-gui-build/lanes-189e989/REPORT.md) · lanes-189e989
- [Windows Mica Viewer 合并后验收](Mica2-windows-gui-build/lanes-83cc798/REPORT.md) · lanes-83cc798

## 发行验证

- [Mica 2.0.0 Linux 云端预演产物验证](Mica2-release-2-build/evidence/wsl-linux/ci-17458f8/SUMMARY.md) · ci-17458f8
- [Mica 2.0.0 Linux 本地候选包复验](Mica2-release-2-build/evidence/wsl-linux/rc-17458f8/SUMMARY.md) · rc-17458f8
- [Mica 2.0.0 · main 云端预演 Linux 小样复核](Mica2-release-2-build/release-validation/main-c6c856c/linux-smoke/SUMMARY.md) · linux-smoke
- [Mica 2.0.0 主线发行复核](Mica2-release-2-build/release-validation/main-c6c856c/REPORT.md) · main-c6c856c
- [Mica v2.0.0 正式 Linux 发行包 WSL2 复核](Mica2-release-2-build/release-validation/public-v2.0.0-53266263275/linux-smoke/SUMMARY.md) · linux-smoke
- [Mica v2.0.0 正式发布复核](Mica2-release-2-build/release-validation/public-v2.0.0-53266263275/REPORT.md) · public-v2.0.0-53266263275
- [Mica 2.0.0 发行候选验收](Mica2-release-2-build/release-validation/rc-17458f8/REPORT.md) · rc-17458f8
- [Mica 2.0.0 发行预演](Mica2-release-2-build/release-validation/REPORT.md) · release-validation
