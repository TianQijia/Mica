# Mica 2.0.0 Linux 云端预演产物验证

[TianQijia/Mica · Release Mica #53170844482](https://github.com/TianQijia/Mica/actions/runs/53170844482)，分支 feature/mica2-release-2，提交 17458f832daa33e8c98e3d02af2efa6babb04429。工作流由 workflow_dispatch 手动触发，第一次运行。两项 Linux 构建均成功。此报告只验证本次 Linux 作业的实物，未校验最终聚合包，也未执行发布。

| Linux x86-64 | Actions 产物 ID | tar.gz 字节 | tar.gz SHA-256 |
| --- | ---: | ---: | --- |
| CPU | 18414547224 | 13,116,459 | bfc6af1e9918e56b4fdcc9c0d6f40cd6ce10212006ffcd04285b86d3ee7a7d6a |
| CUDA | 18414127615 | 19,949,057 | 5c1e6ff773e8719baadf1ab5d37cf2c66082f38592f9abbb86a4ee1f52def026 |

- 分别核对 GitHub 提供的 ZIP 摘要、ZIP 内原始两个成员、独立 SHA-256、对应工作流标识及分支提交，逐字节复制到 WSL2 后再次核对。原始 ZIP 另存于本报告目录，归档及校验和保留在 build/release-validation/rc-17458f8/artifacts 下对应的 mica-linux-cpu 和 mica-linux-cuda 文件夹内。
- 测试源树 801 个文件全部与指定提交的 Git 归档核对。Ubuntu 24.04 WSL2 解包运行两个云端包，核对了每包 15 个常规文件、VERSION、三入口版本、禁用 GPU 后的 CPU 路径、标准和快速档、批量和部分提取、损坏输入和回滚。CUDA 包还在 NVIDIA GeForce RTX 5060 上运行了 sm_120 原生和强制 compute_75 PTX 检查，未在其他实物 GPU 上运行。
- 冻结的 0008685 Linux CPU 程序写出四个小型合成旧档。新包分别验证、还原 GSC1 原件、GSA1 和 SHPACK1 目录树、SHC 解码像素，共 8/8 通过，见 legacy.csv。
- 云端与本机 rc-17458f8 的 tar.gz 摘要不同。两包分别只有 mica、shc、shpack 三个成员变化。readelf 各节 SHA-256 与 cmp 全文件对照表明，六个 ELF 每个仅变动 21 字节，20 字节在 .note.gnu.build-id 的标识值，1 字节在 .comment 的 GCC Ubuntu 包修订号。云端为 13.3.0-6ubuntu2~24.04.1，本地为 13.3.0-6ubuntu2~24.04.2。无调试信息节，其他全部字节，包括 .text、.rodata 和 CUDA 的 1 份 PTX 与 7 份 cubin，完全一致。证据见 elf.csv、elf.json、readelf 与 cmp 原始输出。未单独重建不同版本的链接器来推断 GNU Build ID 的具体生成原因。
- 本地 SHA-256 仅用于对照。聚合复核应使用表内云端 tar.gz 的 SHA-256。检查过程未修改下载产物，未上传、安装或发布。
