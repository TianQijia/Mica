# Windows x64 · SHC 菜单补测 · 2026-12-30

[双端合表](../summary.md) · [Windows 菜单评分](../2026-12-30-windows-x64-rtx5060/menu.md) · [Apple M4](../2026-12-30-macos-m4/menu.md) · [单图 CSV](images.csv) · [分组 CSV](groups.csv)

**Windows 11 x64 · Intel Core Ultra 7 265 · 32 GiB · 5 个 CPU 档**

每档使用相同的 2,843 张 PNG。5,686 次 SPD1 / FUS1 测试和 8,529 次库封装测试，共 **14,215 次**无损像素校验全部通过。每档含 716 张透明图，全透明处的 RGB 也参与校验。

| 档位 | 输出字节 | 节省 | 编码 ms/张 | 解码 ms/张 |
|---|---:|---:|---:|---:|
| SPD1 | 731,621,078 | 35.19% | 17.004 | 8.967 |
| FUS1 | 734,457,574 | 34.94% | 23.145 | 9.770 |
| JXL1 e1 | 993,733,418 | 11.97% | 2.193 | 2.795 |
| JXL1 e3 | 840,722,361 | 25.52% | 16.420 | 6.430 |
| WBP1 z4 | 796,564,226 | 29.44% | 83.259 | 4.145 |

SPD1 与 FUS1 在两台机器上的各组输出字节数分别一致。JPEG XL e1、e3 与 WebP z4 测量完整 SHC 文件，包含校验、透明通道和封装开销。独立格式见[首轮全量报告](../2026-12-30-windows-x64-rtx5060/README.zh-CN.md)。

## 如何计分

- 全量沿用首轮 9 个固定 SHC 档位，再加入这 5 项。Windows 独立计算 14 项的体积、压缩速度、打开速度和 ◆。本目录的 CSV 不单独给 5 个补测档排名。
- 抽样沿用 [RTX 5060 配对测试](../2026-12-30-windows-gpu/nvidia.csv)中 PYM1、PYF1 的 CPU 和 GPU 结果。每图预热后测三轮，按每图中位数求平均。[FUS1 基准](fusion-reference.csv)从同一组 13 张图的全量单轮记录提取，未预热。两批计时方式有别，分数只供参考，抽样不参与 ◆。
- 未完整测量的档位保留空值。没有用中断批次、云端实例或 Mac 耗时代替本机数据。Windows x86、x64 和不同适配器均使用同一份 Windows x64 参考分。

## Reproducibility

These are two complete single passes with no warm-up on the [original Windows workstation](../2026-12-30-windows-x64-rtx5060/method.md). The two commands used the same [50893d0 worker](https://github.com/TianQijia/Mica/tree/50893d038b93d7b7620d9ce32db2b3a0f9092e0f) and a [12dc1b8 driver](https://github.com/TianQijia/Mica/tree/12dc1b8f96e26757eecfc9cac6bed9262ae54623). The second invocation expanded the driver's list of accepted mode names. The current [benchmark driver](../../scripts/benchmark-images.py) accepts both mode lists directly.

~~~powershell
$env:MICA_GPU = "cpu"
$run = New-Item -ItemType Directory -Path ("build/benchmarks/menu-" + (Get-Date -Format yyyyMMdd-HHmmss))
python -B scripts/benchmark-images.py --all --modes speed fusion --csv "$run/pair.csv" --json "$run/pair.json"
python -B scripts/benchmark-images.py --all --modes jxl1 jxl webp --csv "$run/wrappers.csv" --json "$run/wrappers.json"
~~~

The complete input contains 1,128,850,607 bytes and 1,278,278,638 pixels. The [paired JSON](speed-fusion.json) preserves the first pass and its per-group measurements. Its frontier compares only SPD1 and FUS1. The [combined table](../summary.md) recalculates the frontier for each platform. The original worker predates the later row-buffer optimization.

| File | SHA-256 |
|---|---|
| QOI input manifest | `019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b` |
| Worker | `da90c70d1540647cfbd9ba905e5802dd01081fa2b7f608de16d4bb8e6dbf7f23` |
| SPD1 / FUS1 trial log | `3d3af4aa28714ee97d1aeaf757963d46a3e5a16fa56d18bd14d66778dc23470b` |
| JXL1 / WBP1 trial log | `87a1f56db40fac30c3e288d0f1f759322cd5a96189c11ec0de831581847709c0` |
| JXL1 / WBP1 original JSON | `0c2170eec26a3fda78967bef5aac64ca22fa39cbd473bdef1c36e5fd3f7386b2` |
