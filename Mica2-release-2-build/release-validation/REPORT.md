# Mica 2.0.0 发行预演

[公共版本及包装分支](https://github.com/TianQijia/Mica/tree/68a662eab449931aa55d24d10bf9906b98396b32) 已推送。当前内容仅用于发行前验证。未在 main 上改动、安装、打标签或发布。

| 组成 | 版本 |
|---|---|
| 主线基准 | `786d08fe437f670db2a7e1aea6fa60d8d36ef17b` |
| [共用核心 #30](https://github.com/TianQijia/Mica/pull/30) | `463b65d78315616f94062022880734388c668cee` |
| [Windows 界面 #29](https://github.com/TianQijia/Mica/pull/29) | `747e7e3594762242696a9ca65b5fe859e4b6998e` |
| [Mac 界面 #28](https://github.com/TianQijia/Mica/pull/28) | `7e5ed02bcd63ff896c3d4357a6650991b1c1de5c` |
| [Mac 打包](https://github.com/TianQijia/Mica/commit/e04049ccbf53f52d9ff706b44f3e3b62c452b227) | `e04049ccbf53f52d9ff706b44f3e3b62c452b227` |
| 版本源 | `0926f2dced532c1273fabc685a032bae30c45479` |
| 公共打包分支 | `68a662eab449931aa55d24d10bf9906b98396b32` |
| 隔离整合的 Git 树对象 | `273cd65102196164c617544dea6674b9ccaa1853` |

整合预演使用临时 Git 索引，并未生成产品发布提交。Windows 试包的 297 个编译、包装和测试相关文件与该树一致。Linux 原试包与该树的 CMake 差异限于 Windows Viewer 目标，用整合树重新配置构建、打包、解压测试后，两包 SHA-256 均与上一轮相同。快照输入

## 已实际验收的本地试包

五个包的名称、清单和 SHA-256 已复核，文件均在此 Windows 工作区。五包校验清单 与 双语发行说明预览 供核对，正式发布使用同一次构建的八包清单。

| 包 | 字节 | 已验收入口 |
|---|---:|---|
| Windows x86 | 19,951,101 | 32 位 CPU、Viewer、兼容应用、三个命令、解码 SDK |
| Windows x64 | 20,928,038 | 64 位 CPU、Viewer、兼容应用、三个命令、解码 SDK |
| Windows x64 CUDA | 29,598,992 | 显式 CPU 和 RTX 5060 两条路径 |
| Linux x64 CPU | 13,116,459 | WSL2 Ubuntu 24.04.4 CPU，三个命令 |
| Linux x64 CUDA | 19,949,054 | WSL2，隐藏 GPU、原生 sm_120 及强制 PTX |

- Windows 实际解压四组验收均强制要求原生窗口。标准档和快速档分别与 CLI 归档逐字节相同。旧 SHC 和 SHPACK1 均实际打开，SDK 示例编译并与源像素比对。三个 CLI 的版本、损坏回滚和旧档测试另行通过。Windows 矩阵 · 窗口截图
- Linux 的 64 组 GSC/GSA 互读和 8 组旧档恢复均通过，11 个异常包被拒绝。Linux 验收报告 · 整合快照复测
- Windows 和 WSL 使用同一块 RTX 5060。未在裸机 Linux、真正无驱动的主机或其他六种 NVIDIA 架构上执行。Mac 应用 ZIP、独立 CLI ZIP 和单应用 PKG 的真机试包由 Mac 会话验收。此目录不包含 Mac 二进制文件。
- 本地运行 actionlint、版本检查和发行汇总的 10 个自动化用例。用例使用小型合成文件测试漏包、名称、重复、校验和、版本标签和双语说明等条件。未对外发布，也未将本地的试包当作云端构建结果。

## 待正式验收

需独立确认 #30、#29 及含进度和计时接入的 #28。按最终主线整合 Mac 打包与公共发行分支，再在同一主线 SHA 上预演所有平台。手动运行 Release Mica 仅生成临时构建产物，正式发布需要另行确认。历史标签及已有安装保持原状。
