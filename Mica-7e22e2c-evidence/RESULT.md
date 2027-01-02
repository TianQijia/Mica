# Mica 7e22e2c · Windows / Ubuntu 原生验证

**原始提交存在两处 Windows 问题。** 四种生产构建均已实际编解码。完整原版 CTest 和两项补丁复测分开记录。

[计时、内存和完整散列](PERFORMANCE.md) · [可筛选汇总](bench.csv) · 按图片拆分 · [28 组互读](interop-28.csv)

## 固定版本与隔离

原验证树为 `Mica-7e22e2c-check`，固定 [7e22e2c](https://github.com/TianQijia/Mica/commit/7e22e2ca81caa354c8632d9d08c307265f115f5f)，没有源码改动。两处 Windows 修补仅放在 `Mica-7e22e2c-linkfix`，相同起点，未提交。组合补丁 可直接执行 git apply --check。

| 构建 | 原始 CTest | 两项修补后 |
|---|---|---|
| Windows CPU | 28 过、3 失败、1 跳过 | 31 过、1 跳过 |
| Windows CUDA | 44 过、3 失败、1 跳过 | 47 过、1 跳过 |
| Ubuntu WSL2 CPU | 8/8 | Windows 专项修补 |
| Ubuntu WSL2 CUDA | 27/27 | Windows 专项修补 |

两组 Windows 的跳过项均为没有 AMD 硬件。原版的 spd2_frames 和 spd2_vectors 因未链接 shlimit::windowsBudgetBytes 无法产生测试程序。其余目标允许独立构建后执行完整测试，保留失败项。windows_studio 因旧 shpack --devices 被错误路由为 JSON 而失败。独立修补涉及 测试链接 和 原设备列表。

## 真机、选择器和拟合

- 主机为 Intel Core Ultra 7 265，Windows 11 x64 与 Ubuntu 24.04.4 WSL2 共用 PCI 0x2D0510DE 的 RTX 5060，驱动 595.95、SM 12.0。实际运行 sm_120 CUBIN 及强制 compute_75 PTX。Windows ABI 记录 · Linux ABI 记录。
- Windows 190 次命令与 Linux 212 次命令覆盖 JSON 枚举、显式选项覆盖冲突环境、auto、nvidia 别名、不可用设备与错误环境值。Ubuntu 另用动态加载器排除驱动目录，自动选择能完成 SPD2 CPU，强制 CUDA 明确失败。原版已选中 CUDA 后的非法代码选项没有被吞掉。Windows CPU 版保留第一代 D3D11 和 DXGI 系统导入，未卸载真实驱动，不声称在无显卡 Windows 裸机验证过。
- 同一张 kodim01.png 默认像素模式下，Windows CPU jobs=1 与 WSL2 CPU jobs=4 均发出 mode 5，拟合 1 次、66,900 个样本、764 个非零参数。输出 483,826 B，SHA-256 为 `1f41b0e2624e0545eb8390501e2117aeaa9e7bed1d0de7b707009f321c8df592`。
- 13 图默认像素流在两端 CPU ×1、CPU ×4 与 CUDA 下单图逐一相同。CPU ×4 相对 CPU ×1 有明显收益，但四作业解码仍慢于 SPD1。在 Windows 默认档，网页截图 amazon.com.png 的 SPD2 四作业解码约 239.9 ms，旧 speed 路径约 100.4 ms，是这批图片中绝对差距最大的一张。

## 互读与私有样包

7 个写入来源 × 4 个读端全部通过，验证像素 392 次、原件 616 次和归档 56 次。每组含模式 1–5，校验透明像素下的 RGB、元数据、原件和损坏拒绝。另测试 SHC 和 SHPACK1。组合包内的 5 个 ZIP、Office 与 gzip 输入在不同主机字节有差异，内部文档相同。输入差异和[编码比较](canonical-output-comparisons.json)可复查。性能使用独立、相同输入。


## 复现与交付

原始构建使用 scripts/build-windows.py --arch x64 --benchmark --test 和 scripts/build-linux.py --test --benchmark，另加 Windows --cuda 或 Linux --gpu-tests。Linux CPU 与 CUDA 分开构建。Windows 链接失败后单独构建 shc、shpack、mica-bench 三个生产目标。Windows CPU · Windows CUDA · Linux CPU · Linux CUDA。

热态测量使用 hot.cpp 和 外部链接脚本。端到端测量见 measure.py。所有模式、输入、输出文件及散列均有明细。数据汇总在 [PERFORMANCE.md](PERFORMANCE.md)。第三个提交的验证在另一目录，未混入这些数据。

供团队复核的纯文本证据 ZIP仅包含归一化后的计时、元数据、测试与散列。没有向其他会话发送附件。原件、源档和私有链接未收入该 ZIP。
