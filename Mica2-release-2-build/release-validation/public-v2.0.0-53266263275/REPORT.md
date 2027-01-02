# Mica v2.0.0 正式发布复核

[公开发行页](https://github.com/TianQijia/Mica/releases/tag/v2.0.0) · [标签发布工作流](https://github.com/TianQijia/Mica/actions/runs/53266263275) · [正式校验清单](https://github.com/TianQijia/Mica/releases/download/v2.0.0/SHA256SUMS.txt) · 正式双语说明

匿名访问 [latest](https://github.com/TianQijia/Mica/releases/latest) 已跳转到本版并返回 HTTP 200。GitHub 发布于 2027-01-02T07:43:50Z。截至 2027-01-02 07:46:19 UTC，GitHub 返回的最新正式版为 [Mica v2.0.0](https://github.com/TianQijia/Mica/releases/tag/v2.0.0)，Release ID 为 507365882。draft 与 prerelease 均为 false。核对了线上发布正文与标签版本的 CHANGELOG，英文、中文及 6 个文档链接 均通过。

带注释标签对象 `f9aa6869314414df7634f1d6f6a6477ec8413f6a` 解引用后指向 [`c6c856cda95c55f4b47c9db18624b7661254d775`](https://github.com/TianQijia/Mica/commit/c6c856cda95c55f4b47c9db18624b7661254d775)，与 main 和发布运行的源码提交一致。运行 53266263275 由 push 触发，尝试次数 1。构建、测试、汇总、正式发布均成功，按配置跳过全量 QOI。

## 正式资产

所有文件均使用公开下载链接重新获取。HTTP 成功，9 项大小和 SHA-256 分别符合 GitHub asset 元数据。8 个发行包全部符合统一校验清单。使用 Python、PowerShell Get-FileHash 和 GNU sha256sum 复核。下表链接指向公开文件，下载副本保存在 public 目录。

| 正式公开文件 | 字节 | SHA-256 |
|---|---:|---|
| [Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz](https://github.com/TianQijia/Mica/releases/download/v2.0.0/Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz) | 13,116,444 | `c1816210307e8ed5ba23877a8b7f783abd4df4cf12b6ab8ef380294c71f49296` |
| [Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz](https://github.com/TianQijia/Mica/releases/download/v2.0.0/Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz) | 19,949,060 | `366b43a0c6df4312afe62101041d010957ee1cb3194e108496193d963e142ba5` |
| [Mica-2.0.0-Windows-x64-CUDA.zip](https://github.com/TianQijia/Mica/releases/download/v2.0.0/Mica-2.0.0-Windows-x64-CUDA.zip) | 29,598,994 | `146b0abfa96c91888e798953c54188400ff5a56e59d6bc98741edb855153d23b` |
| [Mica-2.0.0-Windows-x64.zip](https://github.com/TianQijia/Mica/releases/download/v2.0.0/Mica-2.0.0-Windows-x64.zip) | 20,928,041 | `6cfd3d97f506eed9bd8fa1088206cf273c194312bea0525acf25f173f5959202` |
| [Mica-2.0.0-Windows-x86.zip](https://github.com/TianQijia/Mica/releases/download/v2.0.0/Mica-2.0.0-Windows-x86.zip) | 19,951,099 | `923c7bcc9dcf1b27e9c8c59a5ca8c95b6f764bdd4743665f376d9500b0cb663a` |
| [Mica-2.0.0-macOS-arm64.pkg](https://github.com/TianQijia/Mica/releases/download/v2.0.0/Mica-2.0.0-macOS-arm64.pkg) | 7,815,477 | `2868b0dca3e2e65d54185153df24d0e19eb9ce458da869f69b474fd1a9c59689` |
| [Mica-2.0.0-macOS-arm64.zip](https://github.com/TianQijia/Mica/releases/download/v2.0.0/Mica-2.0.0-macOS-arm64.zip) | 7,801,838 | `5ada7007bb023a68ea1d8a6f8875167d1de12fae1137c98a71c2599a6b0e9082` |
| [Mica-CLI-2.0.0-macOS-arm64.zip](https://github.com/TianQijia/Mica/releases/download/v2.0.0/Mica-CLI-2.0.0-macOS-arm64.zip) | 9,118,216 | `8277c3301e2d775a9453c4009955a155988015667b0c8f508af8838f7a7394e7` |
| [SHA256SUMS.txt](https://github.com/TianQijia/Mica/releases/download/v2.0.0/SHA256SUMS.txt) | 772 | `cb106cc49ad40adbd754f2fbaa167769943f221b1b2dbfbc039792bcc87624b2` |

GitHub 元数据 · 最新版本 · 下载结果 · PowerShell · GNU · 包内核查 · 工作流与标签

## Windows 正式包

在 Windows 11 x64 上分别从三个公开 ZIP 启动 Viewer 和命令行，x86 通过 WoW64 运行。标准、快速两档各自的 CLI 和 Viewer 打包结果逐字节一致。12 次还原全部匹配同一份合成样本，CPU 两包和 CUDA 包都做了校验。还验证了兼容程序与随包解码 SDK。临时验收脚本先后发现 JSON 元数据层级 和 LoadResource 名称冲突 两处问题。只修正本地验收脚本，随后对三个正式包从头复测通过。

| 包 | 实测设备 | 设备内存峰值（字节） | 还原 |
|---|---|---:|---:|
| Mica-2.0.0-Windows-x64.zip | SPD2 CPU | 0 | 4/4 |
| Mica-2.0.0-Windows-x64-CUDA.zip | NVIDIA GeForce RTX 5060 | 197,984,256 | 4/4 |
| Mica-2.0.0-Windows-x86.zip | SPD2 CPU | 0 | 4/4 |

[实测详情](windows-smoke/summary.json) 记录原件树摘要 `c99fb3652b6363ec6f4254e20c506fc21a700ff1b52c360f8786ee066a19cf86`，同时保留了实测各档的归档摘要。

## Linux 正式包

WSL2 的原生 ext4 临时目录内完成 CPU 与 RTX 5060 CUDA 验收，输入 99,930 字节，含合成 PNG、文本和空目录。两个后端各自完成 GSA 和 GSC 打包、校验和解包，12 次操作全部成功。原件逐字节一致。三条命令版本均对应 2.0.0。

| 后端 | 格式 | 设备内存峰值（字节） | 测试归档 SHA-256 |
|---|---|---:|---|
| CPU | GSA | 0 | `0f6f700f58a43016c4f7fb74a388c2b8263282364ae36b48fa1098273c9fdc04` |
| CPU | GSC | 0 | `2823a966441c30eca3a161fb273d532e52dfcc0e5b6af834cd45f1af4a214520` |
| CUDA | GSA | 3,342,336 | `0f6f700f58a43016c4f7fb74a388c2b8263282364ae36b48fa1098273c9fdc04` |
| CUDA | GSC | 3,604,480 | `2823a966441c30eca3a161fb273d532e52dfcc0e5b6af834cd45f1af4a214520` |

[WSL2 记录](linux-smoke/SUMMARY.md) · [设备与命令结果](linux-smoke/summary.json) · 原始输出

## macOS 和验证边界

已核对三个正式 Mac 下载包的 arm64 架构、版本、包结构和 PKG 载荷。应用 ZIP 与 PKG 内的 8 个文件完全相同，内嵌 mica 与独立 CLI 摘要同为 `69134afa47a578a8c1cd7d0be942ca5b942449912e39e77a853911e51692abe9`。本线程的 Mac 检查限于构建记录和下载内容，Mac 实机另行验收。

Windows 可执行程序和 Mac 安装包未签名，Mac 可执行文件采用临时签名，未经公证。Linux 本轮为 WSL2 的 ext4，未覆盖裸机 Linux 或 /mnt/c 挂载输出。先前预演中，本机 /mnt/c 的 9p 挂载不支持独占原子改名，因此本次使用 ext4。未覆盖安装、未改动标签、源码或发布设置，未运行大型数据集。
