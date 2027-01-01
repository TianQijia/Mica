# Mica for macOS

Apple silicon · macOS 26+ · AppKit / Objective-C++ · [构建依赖](../../../../../docs/BUILD.md) · [图片接口](../../../../../docs/MICA-IMAGE-API.md) · [查看器与任务事件](../../../../../docs/MICA-VIEWER.md)

从仓库根目录构建独立第二代桌面应用。首轮会构建旧版解码器及其依赖，可复用仓库已经支持的 MICA_JXL_DIR 和 SHPACK_ZNG_DIR。单独编译的应用不依赖外部 CLI。

```sh
src/frontends/macos/gui/mica/build.sh
open build/macos/mica/Mica.app
```

## 常用操作

- **打开**　⌘O 或拖入文件。GSC 首屏仅读取头部，空格预览，⌘K 单独校验。B2 预览支持缩放、平移、⌘0 适应、⌘1 实际大小及 Esc 返回。有原件时导出原字节，仅有像素时导出 PNG。
- **归档**　勾选决定提取范围，焦点决定预览。⌘F 查找，⌘A 选择可见项。页脚复核已选范围，右下切换列表、画廊和紧凑视图。清空勾选可提取整包。提取时选择一个新目录的名称。
- **创建**　⌘N 建一个归档。⇧⌘N 创建一个或多个独立 GSC。多张图片共用队列和输出目录。默认保留原件。只在全部来源均为 PNG 时提供像素模式，最终由底层验证兼容性。可在文件菜单批量导出整个 GSC 目录。
- **兼容**　旧 SHC 可查看、校验、导出 PNG。SHPACK1 可列目录、校验、提取单项或整包。未提供内容预览的旧归档和普通文档可以直接提取。旧版接口没有每任务进度时显示不定进度，取消以旧接口返回后的检查点为准。

## 执行与内存

同一窗口共用一个串行后台队列。每项操作独立持有 ReadOptions、Usage 和取消标记。前端订阅 onProgress，按最多 24 Hz 合并中间更新，终态由完成路径单独接收。百分比、阶段及发布结果来自公共层。进度面板的取消按钮与 ⌘. 发出协作式取消。

归档与独立 GSC 的预览不创建临时解压文件。「显示 → 预览内存上限」可选择 64、128 或 192 MiB，默认为 192 MiB。应用把同一预算交给内存读取和图像转换。更改上限时先撤销旧预览、释放画布及队列缓存，再接收新请求。底层工作区与系统分配另计。切图、关闭、取消或失败时丢弃旧结果。本地图片队列只缓存独立缩略图，最长边 1440 像素，按行距计费，最多使用所选上限的八分之一（8、16 或 24 MiB），最多 128 项，按最近使用顺序淘汰。关闭文档、内存压力或闲置 60 秒清理缓存。

校验状态绑定当前文件的设备号、inode、长度和纳秒级修改及状态变更时间。监听原文件的写入、替换和移除事件，并在窗口再次激活、请求开始及结果返回时核对快照。源文件变化时清除旧图和校验结论，重新读取可用文件的头部或目录。

## Mac 发行包

仓库根目录的 VERSION 指定 2.x 版本时，运行 `make build`、`make test` 和 `make package`。构建保留第一代组件用于兼容测试。发行物包含单应用 ZIP、CLI ZIP（主命令 mica 和兼容命令 shc、shpack） 和仅安装 Mica.app 的 PKG。包和校验清单位于 `dist/<版本>/`。构建脚本使用本地 ad hoc 签名，未配置 Developer ID 或公证。

应用内的 `Contents/Helpers/mica` 与独立 CLI 包中的 `mica` 逐字节相同。两个可执行文件分目录放置，以支持不区分大小写的卷。安装应用后可按需执行 `./scripts/install-cli.sh mica` 创建命令入口。安装包不会修改 PATH。第一代文件仍由统一入口读取。

## AppKit 回归

在已登录的桌面执行。使用已有 CPU CLI，或先运行 make build-cpu。夹具目录和每次输出目录必须是新的路径。请通过下方脚本运行测试。脚本在临时目录生成 Mica UI Tests，使用独立 bundle ID，不注册文档类型，结束时自动清理。测试会打开应用窗口并在结束后关闭。默认通过 AppKit 记录视图，设置 MC_WINDOW_CAPTURE=1 可在允许屏幕录制的会话中仅捕获本应用窗口。

```sh
work=$(mktemp -d -t mica-ui)
python3 -B tests/cross_platform/viewer_fixtures.py "$work/fixtures" --bin build/cpu/bin --backend cpu
python3 -B tests/macos/mica_budget_fixture.py "$work/fixtures" --bin build/cpu/bin
ui=src/frontends/macos/gui/mica/build.sh
MC_LIGHT=1 "$ui" --test "$work/fixtures" "$work/light" cpu
"$ui" --test "$work/fixtures" "$work/dark" metal
```

测试走同一控制器、按钮和公共任务。包含同路径替换、同长度原位改写以及真实 67.5 MiB 解码任务中降至 64 MiB、提高上限后恢复的回归。文件选择步骤使用测试目标路径。覆盖实际渲染的提取标题颜色、选择范围、内存读图、错误恢复、批量转换、原件核对、关闭及取消。可在夹具目录加入 old.shc 与 old.shpack 补测旧文件，或加入 Kodak.png 与 Kodak.gsc 补测实图和压力回收。加入名为 many 的目录并放入足够使打包持续超过 1 秒的图片，可观察真实进度、取消与回滚。大图和运行截图只保留在本机。
