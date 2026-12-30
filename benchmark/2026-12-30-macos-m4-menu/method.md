# 测量条件 · Apple M4

- 本地开发版从 `cfd2377` 开始，合入的 Windows 脚本更新至 `12dc1b8`。两次构建使用相同的固定单图编码器。单图测量不含 Archive 打包策略，归档单独使用最终三档实现。
- Apple M4 · 32 GiB · macOS 26.5.2 arm64 · Pillow 11.3.0。单轮，不预热。归档用 5 个并行任务，Metal 可用，GPU Zstd 关闭，极致压图额外试压预算 60 秒。计时在各自工具内部完成。
- QOI 输入包 SHA-256 `00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d`。选取 13 个分组各第一张合格图片，合计 13,303,577 像素，13,280,833 字节。清单 SHA-256 `765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`。
- 测试时的 `mica-bench` SHA-256 `aa4bf00cbce8c6a7ce4eae2a412e8e2dbf7f1aedd909d0fefa1f93ae50178d83`。测试时的 `shpack` SHA-256 `5077826d6d63be4629b069552a53d878c914d1b4378371140eeec6d722b226a1`。
- 13 张图在所有模式下均完成验证。逐图日志保留在本地。输入筛选和计时方法见[基准说明](../../docs/BENCHMARK.md)。

## SPD1 与 FUS1 全量对照

[补测汇总](speed-fusion.json)记录另一轮 2,843 张图片的全量数据。使用 `50893d0` 的 worker，搭配 `cfd2377` 的脚本，仅在参数列表中允许 `speed fusion`。顺序为 `--all --modes speed fusion`，不预热。2,127 张完全不透明，716 张含透明度，5,686 次均逐通道还原，含透明处 RGB。文件中的 `group_columns` 说明各组行的列序。前沿标记只比较这两档，菜单会重新计算 19 档前沿。

## 复现 13 张抽样

以下命令使用相同候选和参数。运行前按基准说明核对输入。单图、归档结果分别写到新目录。

~~~sh
make build
make benchmark-tools
run=build/benchmarks/m4-menu
mkdir -p "$run"
python3 -B scripts/benchmark-images.py --per-group 1 --modes turbo speed archive jxl1 jxl jxl7 webp hue vivid metalfit fusion dict quick quality light chroma pro fitted prism dense context fastmetal fastcpu metal cpu --json "$run/images.json" --csv "$run/trials.csv"
python3 -B scripts/benchmark-archive.py --per-group 1 --jobs 5 --budget 60 --json "$run/archive.json"
python3 -B scripts/benchmarks/record.py "$run" "$run/tables"
~~~
