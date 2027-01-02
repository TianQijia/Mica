# 参与 Mica 开发

[English](CONTRIBUTING.md) · [行为准则](CODE_OF_CONDUCT.md) · [安全报告](SECURITY.md)

**无需协作者邀请**，从自己的公开 Fork 就能提交拉取请求（PR）。中文、英文都可以。发现疑似安全漏洞时，请按 [SECURITY.md](SECURITY.md) **仅通过私密渠道报告**。请勿在公开 Issue、Fork 或 PR 中披露细节。

## 从 Fork 到提交 PR

1. 先查阅[已有 Issue](https://github.com/TianQijia/Mica/issues) 和[待合并的 PR](https://github.com/TianQijia/Mica/pulls)。新编解码器或文件格式变更建议先发起[编解码提案](https://github.com/TianQijia/Mica/issues/new?template=codec_proposal.yml)，讨论兼容性。小修复可直接提交 PR。
2. 在 GitHub [Fork Mica](https://github.com/TianQijia/Mica/fork)，将下方的 `YOUR-USERNAME` 换成自己的 GitHub 用户名。前三条命令只需执行一次。之后每项改动都从上游最新的 `main` 新建分支，按改动内容替换示例分支名。

~~~sh
git clone https://github.com/YOUR-USERNAME/Mica.git
cd Mica
git remote add upstream https://github.com/TianQijia/Mica.git
git fetch upstream
git switch --no-track -c fix/alpha-preview upstream/main
~~~

3. 每个 PR 聚焦一件事，沿用附近代码的风格。修复缺陷时补上回归测试。可参考[架构说明](docs/ARCHITECTURE.md)定位模块，再按下表验证。
4. 确认本地已配置真实的 GitHub 提交身份（`git config user.name` 与 `git config user.email`，请勿使用临时占位名称或无账号前缀的 `noreply@users.noreply.github.com`）。仅暂存本次改动的文件，运行 `git diff --cached` 检查内容，用简短说明提交。运行 `git push -u origin HEAD` 将分支推送到自己的 Fork。
5. 向 `TianQijia/Mica` 的 `main` 分支提交 PR。关联相关 Issue，说明改动、测试结果及受硬件等条件限制而未执行的检查。评审后的修改继续推送到同一分支。
6. 合并前，PR 分支须与最新的 `main` 同步并通过必需的自动测试。若上游有新提交，在自己的分支上依次运行 `git fetch upstream` 和 `git merge upstream/main`，解决冲突、重新测试并推送。协作者通过 PR 提交修改，管理员可以直接推送。

## 如何选择测试

先按[构建与测试指南](docs/BUILD.md)准备环境。在仓库根目录运行命令，修改源码后重新构建。

| 改动范围 | 验证方法 |
| --- | --- |
| 只改文档 | 检查链接、命令示例及相关中英文内容。 |
| 代码或构建脚本 | macOS 依次运行 `make build` 和 `make test`；Windows / Linux 运行 `scripts/build-windows.py --test` 或 `scripts/build-linux.py --test`。测试优先使用脚本生成的小样本。 |
| 桌面界面 | 构建后，在已登录桌面的会话中运行 `make test-gui`，其中包含常规测试。手动操作改动涉及的流程，可附局部截图。 |
| 尺寸或内存 | 在支持 Metal 且内存充足的 Mac 上加跑 `make test-large`。固定相同内存预算，核对两个 CLI 的 `--limits`，验证 16K、低内存回退和旧包优化。 |
| 速度或体积 | 按[基准测试指南](docs/BENCHMARK.md)，在相同硬件、输入和参数下对比。报告完整文件字节数、编解码耗时、内存与往返校验结果。评测图片与训练集分开。 |
| 分发打包 | 构建、测试后运行 `make package`，按[发布指南](docs/RELEASING.md)核验产物。发布标签和上传由维护者处理。 |

## 图片与归档改动的兼容性检查

- **GSC1 与 GSA1（Mica 2）：** 保持 `GSC1` 与 `GSA1` 码流在 **SPD2 CPU**、**Metal** 和 **CUDA** 三端完全互通。修改第二代编解码、原件配方（`GPB1`/`MPR1`、`BMP1`、`TIF1`、`IMG1`/`JER1`）或 `mica_viewer` 接口时，需运行 `tests/cross_platform/test_backends.py` 与 `tests/cross_platform/mica_cli.py`，确保默认模式逐字节恢复原件与 SHA-256，且异常时暂存目录完整回滚。
- **旧版 SHC 与 SHPACK1：** 保持旧版 `.shc`、`.shpack` 在 `mica`、`shc`、`shpack` 及 C 解码库中可读。补齐旧文件读取和新文件往返测试。格式有变时说明具体变化，以及旧版读取新数据时的行为。
- Studio 与 Archive 共用 [src/engine/image/input](src/engine/image/input/convert.hpp) 中的 `imageExtensions()`、`canConvert()`、`imagePixels()` 和[图片尺寸与内存限制](src/engine/common/image_limits.hpp)。同步更新界面打开、拖放、预览、命令行帮助及测试。核对 `build/bin/shc --formats` 与 `build/bin/shpack --formats` 输出一致，再用同一组图片在两端做往返测试。
- **SHC** 还原解码后的尺寸与每个 RGBA 值，包括完全透明像素的 RGB。无法处理的输入应明确说明原因。
- **SHPACK** 还原已收录文件的相对路径、原文件名、权限和全部字节。解压后逐文件核对长度和 SHA-256，覆盖内嵌元数据及嵌套归档。禁止再次有损编码 JPEG。无法重编码的图片按普通文件保存。仅在新建归档时递归忽略 `.DS_Store`。优化旧包须保留全部条目，另存为不大于原包的新文件。

## 授权、来源与隐私

请确认你有权将自己的贡献按 Mica 的 [MIT 许可](LICENSE)提交。引入第三方代码、素材、权重或依赖时，在 [THIRD-PARTY.md](THIRD-PARTY.md) 中记录上游链接、版本或提交号、许可证和改动，在源码与发行包中保留必要声明。引用论文或参考实现时，区分借鉴思路与复用代码。

欢迎使用 AI 辅助开发。若 AI 实质参与，请简述使用范围及你如何验证结果。提交者负责准确性、授权与测试。样本应自行生成或有权再分发。请清除代码、日志和截图中的私人路径、个人信息、凭据及未公开作品。生成的二进制文件和数据集请留在本地。
