# Mica 2.0.0 · main 云端预演 Linux 小样复核

[Release Mica 53244590385](https://github.com/TianQijia/Mica/actions/runs/53244590385)，main 提交 `c6c856cda95c55f4b47c9db18624b7661254d775`。使用主会话已核验的本轮 Actions 原始产物，独立复查下列 tar.gz 的 SHA-256、包内清单、程序版本和实际运行。

| Linux x64 | 字节 | SHA-256 |
|---|---:|---|
| CPU | 13,116,444 | `c1816210307e8ed5ba23877a8b7f783abd4df4cf12b6ab8ef380294c71f49296` |
| CUDA | 19,949,060 | `366b43a0c6df4312afe62101041d010957ee1cb3194e108496193d963e142ba5` |

每包包含唯一顶层目录、15 个指定文件。VERSION 与 mica、shc、shpack 均为 2.0.0。WSL2 在 ext4 上测试 99,930 字节的合成图像和文本及空目录，明确选择 SPD2 CPU 和 NVIDIA GeForce RTX 5060（CUDA 13.2，原生 cubin sm_120）。两个后端均通过 GSA 和 GSC 各自的打包、校验、解包和原件逐字节比对，合计 12 次操作。CUDA 打包两次均记录 2 个 GPU 任务，设备缓冲峰值分别为 3,342,336 和 3,604,480 字节。详见 [summary.json](summary.json) 和 events.jsonl。

**本机挂载限制**　首次用 WSL 的 /mnt/c 目录作输出时，CPU 打包完成回读后未能发布文件。独立复现显示，此处 9p 挂载在目标不存在时仍对 `renameat2(RENAME_NOREPLACE)` 返回 EINVAL。原子发布代码使用该操作。保留 首次失败 及 文件系统探测。后续仅将临时输入输出放在 WSL 的 ext4，沿用同一云端程序包，无修改或重打包。已清理两个临时目录。
