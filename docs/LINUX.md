# Mica 2.0.0 on Linux x86-64

## English

Choose **CPU** for a machine without NVIDIA hardware. **CUDA** includes
the CPU backend and supports compatible NVIDIA GPUs through the system
driver. Both packages contain the command lines `mica`, `shc` and `shpack`.
The Linux packages are CLI-only.

The builds target Ubuntu 24.04 x86-64. On another distribution, check
`RUNTIME-LIBRARIES.txt` for the system libraries and symbol versions.
The dynamically linked libraries include OpenSSL 3 and ICU 74. The CUDA
package embeds PTX and native modules. It does not require a CUDA Toolkit
or NVRTC installation at runtime.

Save the archive and the release checksum list `SHA256SUMS.txt` together.
Run the following commands in that directory, replacing `CPU` with `CUDA`
for the GPU package. Local builds and CI artifacts have an individual
`.sha256` file instead. Continue only after the selected file passes.

```sh
name=Mica-2.0.0-Linux-x64-CPU-CLI
if [ -f SHA256SUMS.txt ]; then
    awk -v file="$name.tar.gz" '$2 == file' SHA256SUMS.txt | sha256sum -c -
else
    sha256sum -c "$name.tar.gz.sha256"
fi
```

```sh
tar -xzf "$name.tar.gz"
cd "$name"
./mica --version
./mica devices
```

Check the version and selected backend before packing. To require a
specific backend, use `--backend cpu` or `--backend cuda` on each operation.
With `auto`, a CUDA build can use CPU when the GPU is unavailable.
`./mica devices --backend cuda` checks explicit GPU selection.

The default preset corresponds to **Standard** in the desktop viewer.
Add `--fast` to `pack` for **Fast**. Both preserve the original bytes for
GSA archives and default GSC images. A separate `--pixels` option keeps PNG
pixels only. Choose new output paths and keep archives outside their source
directories. A listing reads metadata. Use `verify` to check all contents.

```sh
./mica pack --jobs 8 photos.gsa photos/
./mica list --json photos.gsa
./mica verify photos.gsa
./mica unpack photos.gsa restored/
./mica pack --fast portrait.gsc portrait.png
./mica inspect --json portrait.gsc
./mica unpack portrait.gsc copy.png
cmp portrait.png copy.png
```

Use `mica` for new GSC and GSA files. Existing SHC and SHPACK1 files can
still be inspected, verified and unpacked. The original `shc` and `shpack`
entry points remain available. See [Mica CLI](MICA-CLI.md) for batch mode,
multi-selection, progress records and legacy syntax.

## 中文

Linux x86-64 提供 CPU 和 CUDA 两种命令行包，都包含 `mica`、`shc` 和
`shpack`。无 NVIDIA 显卡的机器可选 CPU 包。CUDA 包同时包含 CPU 后端，
使用系统中的 NVIDIA 驱动，已内嵌 PTX 和原生模块，运行时无需安装 CUDA Toolkit
或 NVRTC。Linux 包不含图形界面。

构建环境为 Ubuntu 24.04 x86-64。其他发行版请先核对包内
`RUNTIME-LIBRARIES.txt` 的运行库和符号版本，包括 OpenSSL 3 和 ICU 74。
下载后将 `.tar.gz` 与发行版总清单 `SHA256SUMS.txt` 放在一起。本地打包和 CI
产物使用单独的 `.tar.gz.sha256` 文件。用上方第一组命令验证校验和，
确认通过后再解包并检查版本和设备。使用 CUDA 包时把变量 `name` 中的 `CPU`
改成 `CUDA`。程序可从解包目录运行。

`./mica devices --backend cuda` 检查能否使用 NVIDIA 设备。需要限定后端时，
请在每次打包、校验或解压时加 `--backend cpu` 或 `--backend cuda`。
默认的 `auto` 在设备不可用时可以选择 CPU。

`mica pack` 默认使用与桌面端一致的「标准」档，加 `--fast` 切换到「快速」档。
两档都保留 GSA 和默认 GSC 的原件字节。仅保留 PNG 像素时可单独指定
`--pixels`。输出路径必须尚不存在，归档请放在输入目录之外。
`list` 和 `inspect` 用于查看元数据，完整内容校验请运行 `verify`。
旧 SHC 和 SHPACK1 文件仍可读取，原有 `shc` 和 `shpack` 入口保留。
更多批量处理、选择提取与进度选项见 [Mica CLI](MICA-CLI.md)。

## Linux package checks / Linux 分发包自测

Run from a source checkout with Python 3.12 or newer. Use these commands
after building the two configurations described in
[cross-platform validation](CROSS_PLATFORM_VALIDATION.md).

在源码目录使用 Python 3.12 或更新版本，完成两种配置的构建后执行以下命令。

```sh
python3 scripts/package-linux.py --build build/linux-x64
python3 scripts/package-linux.py --build build/linux-cuda-x64 --cuda
python3 -B tests/linux/test_package.py dist/linux/Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz
python3 -B tests/linux/test_package.py dist/linux/Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz --cuda
```

The tests above run with GPU visibility disabled. On real NVIDIA hardware,
add `--gpu` to the last command to exercise CUDA as well.

上面的测试会隐藏 GPU 并验证 CPU 路径。使用真实 NVIDIA 显卡时，可在最后一条
命令末尾加 `--gpu` 额外测试 CUDA。
