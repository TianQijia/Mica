# Mica for macOS

Apple silicon · macOS 26+ · AppKit / Objective-C++ · [构建依赖](../../../../../docs/BUILD.md) · [图片接口](../../../../../docs/MICA-IMAGE-API.md) · [查看器与任务事件](../../../../../docs/MICA-VIEWER.md)

从仓库根目录构建独立第二代桌面应用。首轮会构建旧版解码器及其依赖，可复用仓库已经支持的 MICA_JXL_DIR 和 SHPACK_ZNG_DIR。第一代应用与原有打包入口保留。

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

归档与独立 GSC 的预览不创建临时解压文件。一个活动预览的字节及显示数据预算为 192 MiB，底层工作区与系统分配另计。切图、关闭、取消或失败时丢弃旧结果。本地图片队列只缓存独立缩略图，最长边 1440 像素，按行距计费，24 MiB 或 128 项，按最近使用顺序淘汰。关闭文档、内存压力或闲置 60 秒清理缓存。

## AppKit 回归

在已登录的桌面执行。使用已有 CPU CLI，或先运行 make build-cpu。夹具目录和每次输出目录必须是新的路径。测试版本单独生成 MicaTest.app，使用独立 bundle ID，不注册文档类型。测试会打开应用窗口并在结束后关闭。默认通过 AppKit 记录视图，设置 MC_WINDOW_CAPTURE=1 可在允许屏幕录制的会话中仅捕获本应用窗口。

```sh
work=$(mktemp -d -t mica-ui)
python3 -B tests/cross_platform/viewer_fixtures.py "$work/fixtures" --bin build/cpu/bin --backend cpu
ui=src/frontends/macos/gui/mica/build.sh
MC_LIGHT=1 "$ui" --test "$work/fixtures" "$work/light" cpu
"$ui" --test "$work/fixtures" "$work/dark" metal
```

测试走同一控制器、按钮和公共任务。文件选择步骤使用测试目标路径。覆盖实际渲染的提取标题颜色、选择范围、内存读图、错误恢复、批量转换、原件核对、关闭及取消。可在夹具目录加入 old.shc 与 old.shpack 补测旧文件，或加入 Kodak.png 与 Kodak.gsc 补测实图和压力回收。加入名为 many 的目录并放入足够使打包持续超过 1 秒的图片，可观察真实进度、取消与回滚。大图和运行截图只保留在本机。
