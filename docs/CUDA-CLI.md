# Mica 2 · Windows x64 CUDA

[English](#english) · [项目主页](https://github.com/TianQijia/Mica)

完整解压 CUDA 版 ZIP，双击 `Mica Viewer.exe`。使用命令行时，请在同一目录用 PowerShell 执行 `.\mica.exe --version` 和 `.\mica.exe devices`。以下保留 `shc.exe` 和 `shpack.exe` 的兼容用法。仅需 Windows x64 和支持 CUDA 的 NVIDIA 驱动。使用前先确认计算能力至少为 7.5、驱动能载入内嵌程序，并通过实际编解码自检。

~~~powershell
.\shc.exe --cuda-devices
.\shc.exe --cuda-check
.\shpack.exe --cuda-check
~~~

GTX 1650 属于这一代支持目标。开发机实测 RTX 5060。固件版本无需相同。无可用设备时请先核对驱动、显存余量和环境变量。可用 `$env:MICA_CUDA_DEVICE = "0"` 选择列表中的设备序号。若已设置 `MICA_GPU`，请设为 `nvidia` 或 `auto`。

## 选择保真范围

**需要完整原件**时，以下命令将 `pictures` 目录归档、验证并解到全新目录。归档中的文件可逐字节恢复，包括原有 PNG 的元数据与压缩方式。备份前请核对归档清单。打包忽略 `.DS_Store`，不保存时间戳和访问控制列表。

~~~powershell
.\shpack.exe pack --cuda --jobs 5 --progress .\backup.gsa .\pictures
.\shpack.exe list .\backup.gsa
.\shpack.exe verify .\backup.gsa
.\shpack.exe unpack .\backup.gsa .\restored
~~~

如更看重打包和解包速度，在 `--cuda` 后加 `--fast`。它减少低收益的 PNG 试压，可能增大归档。两个档位都使用 GSA1，解包命令相同。新格式均不使用跨图片图层或图块字典依赖。提取单个文件会访问它所在的批次。

**显式选择 `--pixels`** 时，旧单图像素模式保留直通 RGB/RGBA，包括完全透明处的颜色。支持静态 PNG，含 Adam7 和低位深索引或灰度图。16 位图和动画不受支持。输入和重建 PNG 分别限 512 MiB。新 PNG 使用 GPU 自适应行滤波和主机 zlib 快速压缩，兼容的元数据按原始块保存（含 EXIF、ICC、文本/XMP、色彩和 DPI 等）；文件体积、压缩方式和散列值仍会变化。不支持无损转换的附加块会报错，请用 GSA 保存原件。详见 [GSC PNG 元数据](GSC1-METADATA.md)。

默认单图 GSC 通过 GPU PNG 原件重建复用 GSA1 配方，逐字节还原原 PNG（含压缩信息、调色板、元数据和 SHA-256）。不适合配方的图像按原件字节保存；原件校验不等于源 PNG 像素一定可解码（可用 `--pixels` 严格验证）。详见 [SRC1 源文件契约](GSC1-SOURCE.md)。

~~~powershell
.\shc.exe pack gsc1 .\input.png .\photo.gsc
.\shc.exe pack gsc1 --fast .\input.png .\fast.gsc
.\shc.exe verify .\photo.gsc
.\shc.exe unpack .\photo.gsc .\restored.png
~~~

批量单图转换使用一个 GPU 上下文并复用工作缓冲，每个输出仍是独立 GSC1 帧。递归处理 PNG 或 GSC，保留包含图片的相对目录，非目标扩展名不处理，输出的扩展名统一为小写。读取、GPU 处理和写入交叠；大缓冲同步处理。目标必须是尚不存在的目录，任何失败都不发布部分结果。

~~~powershell
.\shc.exe pack gsc1 --batch .\pictures .\frames
.\shc.exe pack gsc1 --fast --batch .\pictures .\quick-frames
.\shc.exe unpack --batch .\frames .\restored
~~~

输出必须使用尚不存在的文件名或目录名。Mica Viewer 与统一命令行均支持 GSC1 和 GSA1。第一代应用和 SHC 解码 SDK 仅适用于其原有格式。请保留原件和本次程序。无需安装 CUDA Toolkit。其他旧命令继续使用原来的编解码路径。

## English

Extract the ZIP and open PowerShell in the folder containing `Mica Viewer.exe`, `mica.exe`, `shc.exe` and `shpack.exe`. Check `mica --version` and `mica devices`. The commands above use an NVIDIA GPU of compute capability 7.5 or later on x64 Windows. Run the device list and both self-tests first. The installed NVIDIA driver must support one of the embedded CUDA binaries or the PTX fallback. The CUDA Toolkit is only used during development. Tests on an RTX 5060 do not establish the speed of other devices.

- Use `shpack pack --cuda` for byte-exact file recovery. Use `--cuda --fast` to reduce PNG trials at the cost of some space. Both presets use the same GSA1 reader. Verify the archive and check its inventory. The archiver skips `.DS_Store` and omits timestamps and access control lists.
- Default `shc pack gsc1` saves an exact original PNG using GPU replay when profitable; see [SRC1](GSC1-SOURCE.md). Select `--pixels` for lossless pixels in supported static PNG images. Hidden RGB under zero alpha is preserved. Compatible PNG metadata is preserved as original chunks. GPU adaptive row filters and host zlib fast compression produce ordinary compressed PNG files; file bytes change. If metadata cannot be safely copied to RGB(A), the encoder rejects the input; use GSA instead. See [the metadata contract](GSC1-METADATA.md). The encoder rejects 16-bit and animated inputs. Input and exported PNG files each have a 512 MiB limit.
- Choose new, unused output paths. Keep your originals until you have verified the output and tested restoration. **Mica Viewer** and the unified `mica` CLI read and write `GSC1` and `GSA1`; first-generation Studio/Archive GUIs and the SHC C decoder SDK apply only to `.shc` and `.shpack`.

For CLI options use `--help`. The package includes the format notes, third-party notices and license.

Batch CLI: `shc pack gsc1 [--fast] --batch INPUTDIR NEWDIR` and `shc unpack --batch INPUTDIR NEWDIR`. Process supported extensions recursively, preserve the relative paths of images, group original PNG members for GPU recipe processing, reuse one GPU context, and keep each frame independently decodable. The target must not exist; failures do not publish a partial directory. Large host buffers run synchronously to limit overlap memory.

For host-only batch regression tests without a GPU, run `bash tests/cuda/test_batch_host.sh`. On Linux it also builds the real routing code with a test-only fake codec to exercise publication and failure paths. It does not emulate GPU kernels or measure device performance.


Native TIFF support: [TIF1](GSC1-SOURCE.md#tif1--exact-classic-tiff-gpu-reconstruction) preserves compatible classic uncompressed 8-bit strip TIFF originals on the GPU. Unsupported or unprofitable GSC TIFF files use exact opaque storage. GSA1 uses kind 4 for profitable native recipes.
