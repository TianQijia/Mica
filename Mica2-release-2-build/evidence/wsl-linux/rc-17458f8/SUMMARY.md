# Mica 2.0.0 Linux 本地候选包复验

提交 17458f832daa33e8c98e3d02af2efa6babb04429，源码树 d639c5493e642fb16354b7b69a536a1a10b9bac0。WSL2 Ubuntu 24.04 x86-64 本机试包。云端 CI 文件需单独校验，本报告仅覆盖本地生成的归档。

| 本地文件 | 字节 | SHA-256 |
| --- | ---: | --- |
| Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz | 13,116,459 | 7ed6694d2dfe5baf4e59ceeda6216a55de2b27c850706142e97d2bf8eb8c1783 |
| Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz | 19,949,054 | da1b96249aa03fd702ef9eb4e9ffeb67ad56fccd2cbba421f90a227ed382825f |

- 使用该提交的完整 Git 归档核对 WSL 暂存树全部 801 个文件。相较 273cd651 只变更更新日志和五个 macOS 文件。CMake 重新配置后，CPU 和 CUDA 的 Ninja 均判定无需重新编译。随后从该提交重新打包，实测两个本地归档各自与 dry3 和 tree-273cd651 逐字节相同。
- 每包均为唯一顶层目录和 15 个指定文件。VERSION 与源码完全相同。三入口分别报告 Mica 2.0.0、Mica Studio 2.0.0 (SHC)、Mica Archive 2.0.0。解包程序 SHA-256 与对应构建输出一致。
- 两个包均在隐藏显卡后验证 CPU 路径，CUDA 包另在真实 NVIDIA GeForce RTX 5060 使用 sm_120 原生模块及强制 compute_75 PTX 自检。CPU 和 CUDA 各档都通过标准与快速的原件还原、校验、选择提取、损坏输入与回滚。其他显卡架构本轮仅检查模块嵌入。
- 冻结版 0008685 CPU 写入小型合成 GSC1、GSA1、SHC、SHPACK1。两个新包分别验证和解包，8/8 通过。GSC1 比原件，GSA1 与 SHPACK1 比完整目录和文件，SHC 比像素。见 legacy.csv。
- 未安装、发布、上传或打标签。源码校验见 source.json，构建和设备输出见 build.log、test-cpu.log、test-cuda.log、ptx.log。原始证据归档不含程序及输入文件。
