# Mica v2.0.0 正式 Linux 发行包 WSL2 复核

[正式发布](https://github.com/TianQijia/Mica/releases/tag/v2.0.0) · [构建 53266263275](https://github.com/TianQijia/Mica/actions/runs/53266263275) · 提交 c6c856cda95c55f4b47c9db18624b7661254d775

仅使用本次 public/ 下的正式 Linux CPU 和 CUDA 两个 tar.gz。核对标签、工作流、发布元数据和统一 SHA256SUMS.txt 后，将两个包复制到 WSL2 原生 ext4 的独立临时目录。复制前后哈希一致。

| 程序包 | 字节 | SHA-256 | 实测后端 | GSA / GSC 设备缓冲峰值（字节） |
| --- | ---: | --- | --- | ---: |
| Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz | 13,116,444 | c1816210307e8ed5ba23877a8b7f783abd4df4cf12b6ab8ef380294c71f49296 | SPD2 CPU | 0 / 0 |
| Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz | 19,949,060 | 366b43a0c6df4312afe62101041d010957ee1cb3194e108496193d963e142ba5 | NVIDIA GeForce RTX 5060 | 3342336 / 3604480 |

每包唯一顶层目录和 15 个指定文件，VERSION 和三个 CLI 版本均为 2.0.0。使用合成 PNG、文本和空目录，共 99,930 字节。按后端显式选择，各完成 GSA 和 GSC 打包、校验、解包，合计 12 次操作。GSA 比对完整目录和文件 SHA-256，GSC 比对原始字节，全部一致。

CPU 包隐藏 NVIDIA 设备运行。CUDA 包另经 shc --cuda-check 测试原生 sm_120，设备与驱动输出见 [summary.json](summary.json)。所有命令记录见 events.jsonl。已删除 ext4 临时副本和测试输入输出，正式下载文件未修改。
