<img src="assets/mica-archive.svg" width="56" alt="Mica">

# Mica 2.0.0

[中文](README.zh-CN.md) · [Downloads](https://github.com/TianQijia/Mica/releases) · [CLI reference](docs/MICA-CLI.md) · [Build from source](docs/BUILD.md)

Mica works offline. Open **Mica Viewer** on Windows or **Mica** on macOS to browse archives, preview pictures, extract selected files, create archives and batch-encode images. The same `mica` commands work on Windows, macOS and Linux x86-64.

| What you want to keep | Command | What you can restore |
|---|---|---|
| One original image | `mica pack photo.gsc photo.png` | Every byte of the input, including embedded metadata and color profiles |
| A folder of images, documents or other files | `mica pack photos.gsa photos/` | Original file bytes, relative paths and empty directories |
| Only the decoded pixels of a PNG | `mica pack --pixels pixels.gsc photo.png` | A PNG with the same pixels. The original file bytes cannot be recovered in this mode |

**For backups, use the default original mode or a GSA archive.** Keep the source files until you have verified the output and tried restoring it. Version 2.0.0 uses the existing GSC1 and GSA1 formats. The [legacy tools](#legacy-tools) remain available for SHC and SHPACK1.

## Downloads and installation

Choose a package under **Assets** for [v2.0.0](https://github.com/TianQijia/Mica/releases/tag/v2.0.0). Download the shared `SHA256SUMS.txt` alongside it. This file covers all eight packages. Match the SHA-256 for your exact filename before extracting or installing. The desktop controls and most messages are in Simplified Chinese.

| Platform | Package | Use |
|---|---|---|
| Windows 10 (1903+) or 11, x64 | `Mica-2.0.0-Windows-x64.zip` | Standard CPU build for 64-bit Windows |
| Windows x64 with a supported NVIDIA GPU | `Mica-2.0.0-Windows-x64-CUDA.zip` | CPU and CUDA |
| Windows x86 with SSE2 | `Mica-2.0.0-Windows-x86.zip` | 32-bit CPU tools and SDK |
| Apple silicon, macOS 26+ | `Mica-2.0.0-macOS-arm64.zip` | Drag-and-drop installation of `Mica.app` |
| Apple silicon, macOS 26+ | `Mica-2.0.0-macOS-arm64.pkg` | Installer for the same `Mica.app` |
| Apple silicon, macOS 26+ | `Mica-CLI-2.0.0-macOS-arm64.zip` | Standalone command-line tools |
| Linux x86-64 | `Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz` | CPU command-line tools |
| Linux x86-64 with a supported NVIDIA GPU | `Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz` | CPU and CUDA command-line tools |

**Windows.** Extract the whole ZIP into a new folder and open `Mica Viewer.exe`. Keep the matching `mica.exe`, `shc.exe`, `shpack.exe` and the legacy apps `Mica Studio.exe` and `Mica Archive.exe` together. Each ZIP also includes the SHC decoder SDK for its architecture. In PowerShell, run `.\mica.exe --version` from the extracted folder. See the [Windows guide](docs/WINDOWS.md).

**macOS desktop.** Choose either the app ZIP or the PKG. Extract the app ZIP and drag the entire `Mica.app` into Applications, or open the PKG and follow the installer. Both install the same app with an embedded `mica` command. See [Apple's Gatekeeper guidance](https://support.apple.com/en-us/102445) if macOS displays a warning.

**Standalone macOS CLI.** Choose the CLI ZIP if you only need the terminal tools or also want the `shc` and `shpack` compatibility commands. Extract it, open Terminal in the folder containing all three executables and run `./mica --version`. These commands work independently of the desktop app. The macOS 2.0.0 release has no separate Studio or Archive app downloads.

**Linux.** The Linux builds target Ubuntu 24.04 x86-64 and contain command-line tools only. Extract your chosen tarball, then run `./mica --version` inside the extracted directory. Check `RUNTIME-LIBRARIES.txt` for the shared libraries and versions required by the build. See the [Linux guide](docs/LINUX.md).

CUDA packages require a compatible NVIDIA driver. You can run them without installing the CUDA Toolkit. Run `mica devices` to check which backends are available. Use `--backend cpu` for CPU processing, `--backend metal` on Apple silicon or `--backend cuda` with a CUDA build.

## Using the desktop app

- Drag in a `.gsa` archive or `.gsc` image, or press Ctrl+O on Windows or ⌘O on macOS. Press Space to preview a picture and Esc to return. Previewing an archived image uses memory without extracting it to disk.
- In an archive, check the files and folders you want. Review the selection before extracting to a new directory. **An empty selection extracts everything.** Focusing a picture for preview leaves the checkboxes unchanged.
- Press Ctrl+N or ⌘N to create an archive. To encode images as individual GSC files, use Ctrl+E on Windows or ⇧⌘N on macOS. Keep the default mode to export the exact originals later.
- Use **校验** (Verify) to check contents. Opening a GSC initially reads its header. Previewing a picture alone does not verify the complete original.

## First round trip

The examples assume `mica` is on your `PATH`. From the folder containing the executable, substitute `.\mica.exe` in PowerShell or `./mica` in a macOS or Linux terminal. On macOS and Linux you can also run `export PATH="$PWD:$PATH"` from that folder, then change to your working directory. This affects only the current shell.

Start with a directory called `photos` containing `cover.png` and a subdirectory called `album`. Choose new output paths. Mica will refuse to overwrite existing files or directories. **Packing takes the output first. Unpacking takes the input first.**

~~~sh
mica --version
mica devices
mica pack cover.gsc photos/cover.png
mica inspect --json cover.gsc
mica verify cover.gsc
mica unpack cover.gsc restored-cover.png
~~~

Create an archive, check its contents and restore just two entries, or the whole tree.

~~~sh
mica pack --jobs 4 --progress photos.gsa photos/
mica list photos.gsa
mica verify photos.gsa
mica unpack photos.gsa selected cover.png album
mica unpack photos.gsa restored
~~~

A single input directory contributes its contents, so use `cover.png` and `album` exactly as listed. GSA selections are case-sensitive. Selecting a directory includes its descendants. Duplicate or overlapping selections are extracted once. A missing or invalid name fails the operation before publication. Selective extraction verifies the chosen files. Run `verify` to check the entire archive.

For one GSC per supported image, including images in subdirectories, use batch mode.

~~~sh
mica pack --batch frames photos/
mica unpack --batch frames restored-images
~~~

`inspect` and `list` read metadata without initializing a GPU. They do not check the full contents. Use `--fast` to shorten packing trials or `--jobs 1` through `--jobs 8` to set the job budget. See the [CLI reference](docs/MICA-CLI.md) for options, JSON and progress records.

GSA preserves file content and names. It skips `.DS_Store` and rejects symbolic links. File timestamps, ACLs, extended attributes and resource forks are outside its scope. See [GSA1](docs/GSA1.md) for limits and permission handling.

## Legacy tools

`mica` can inspect, verify and unpack older SHC images and SHPACK1 archives. It can also list SHPACK1 entries. SHC exports to PNG. For an older archive, select at most one file or folder at a time, or omit the selection to extract all entries.

~~~sh
mica unpack drawing.shc drawing.png
mica list art.shpack
mica verify art.shpack
mica unpack art.shpack old-files
~~~

**Mica Studio** and **Mica Archive** are the first-generation desktop apps. Their compatibility commands, `shc` and `shpack`, retain the original syntax. Use the [C decoder](src/decoder/shc.h) for SHC pixels. For GSC and GSA integration, see the [C++ viewer API](docs/MICA-VIEWER.md) and [single-image API](docs/MICA-IMAGE-API.md).

<details>
<summary>First-generation guide for Studio, Archive, shc and shpack</summary>

The following settings and examples apply to the original `.shc` and `.shpack` workflows. Studio stores decoded RGB or RGBA pixels, including RGB under fully transparent pixels, and omits the original container and color profile. Archive restores the original files and checks their SHA-256 digests.

### Choosing a legacy codec

Studio and Archive share 26 choices. [Windows](benchmark/2026-12-30-windows-x64-rtx5060/menu.md) and [Mac](benchmark/2026-12-30-macos-m4/menu.md) each use their own QOI measurements. Windows x86, x64 and all adapters share the Windows x64 results. Higher is better for size, encoding speed and decoding speed, with FUS1 set to 100. ◆ marks the platform’s Pareto frontier on 2,843 images. An asterisk marks a 13-image sample. A dash indicates Auto or no local measurement. [Compare both platforms](benchmark/summary.md).

TUR1, SPD1, dual selection, JPEG XL and WebP run on the CPU. MGD1, HUE1 and VIV1 use GPU training. PYM1 and PYF1 offer both CPU and GPU implementations. CPU-only systems have 21 options. Archive supports GPU assistance for cross-image differences and optional Zstandard matching. Archives can be decoded on the CPU.

#### Pixel codecs

Open a single-frame 8-bit **.jxl** or **.webp** in either app or CLI. Studio offers lossless JPEG XL and WebP in **压缩方式**. In Archive choose **像素编码** when creating or optimizing a package. These settings control the image stream inside `.shc` or `.shpack`. Studio exports PNG, while Archive restores the exact original files, including images it stores as ordinary data.

| Setting | Studio · `shc pack MODE` | Archive · `shpack pack --codec MODE` |
|---|---|---|
| Automatic | `auto` (default) | `auto` (default) |
| JPEG XL, fastest / balanced / compact | `jxl1` / `jxl` / `jxl7` | `jxl1` / `jxl` / `jxl7` |
| WebP lossless z4, up to 16,383 px per side | `webp` | `webp` |
| TUR1 / SPD1 / dual selection | `turbo` / `speed` / `archive` | `turbo` / `speed` / `archive` |
| FUS1 / DIC1 | `fusion` / `dict` | `fusion` / `dict` |
| MGD1 / VIV1 / HUE1 | `gpufit` / `vivid` / `hue` | `gpufit` / `vivid` / `hue` |

Run `shpack --codecs` for the full list. Studio samples up to 65,536 pixels with TUR1, SPD1, FUS1, JPEG XL e1/e3 and WebP. Among verified samples within 2% of the smallest, it picks the fastest encoder.

| Archive preset | Flag | Automatic policy |
|---|---|---|
| Fast · 极致快速 | `--fast` | Store original data in blocks without transcoding |
| **Balanced · 智能均衡** | Default | Compare combined encoding and decoding time for SPD1, FUS1, DIC1, HUE1, VIV1 and TUR1 on verified samples |
| Maximum · 极致压图 | `--max` | Start with dual selection between FUS1 and QCH1 Fine, then spend the extra trial budget |

The last two presets allow manual overrides with `--codec`. Archive can choose ordinary storage after including reconstruction costs.

**Archive concurrency.** In Mica Archive, choose 并发任务 on macOS or 并发 on Windows. Auto uses half the logical CPU count, rounded down and clamped to 1–6. Choose 1–8 to set the file task limit for packing, optimizing, verifying and extracting. The equivalent CLI option is `--jobs N`. Internal codec threads can raise the process thread count. For independent CPU packing, choose Balanced and check 独立 CPU. This disables cross-image references and selects CPU processing. The default keeps cross-image search. For a repeatable codec use `shpack pack --cpu --jobs 5 --independent --codec speed out.shpack folder`. Studio and `shc` process one SHC image at a time.

**Reader requirements.** Streams such as TUR1 and QCH1 require Archive 1.6 even when wrapped in IMG1. JXL1 and WBP1 streams require Studio 1.5, libshc 1.3 or Archive 1.4 for their respective formats. To share a single image with an older reader, use `shc pack fusion`. To repackage for an older Archive, extract the originals and create a fresh package with `shpack pack --fast`. Optimizing a package can retain its existing streams.

To try cross-image compression after an independent pack, run `shpack optimize --cpu --jobs 5 --cross-image out.shpack optimized.shpack`. The output keeps the original archive bytes if the second pass saves no space. Choose a new output name for each run.

### Legacy command examples

These examples use the compatibility commands. Run them in a macOS or Linux shell from a directory containing `drawing.png`.

~~~sh
out="$(mktemp -d)"
shc pack auto drawing.png "$out/drawing.shc"
shc info "$out/drawing.shc"
shc verify "$out/drawing.shc"
shc unpack "$out/drawing.shc" "$out/preview.png"

shpack pack --progress "$out/art.shpack" drawing.png
shpack list "$out/art.shpack"
shpack verify "$out/art.shpack"
shpack optimize "$out/art.shpack" "$out/smaller.shpack" --max --budget 60
shpack unpack "$out/smaller.shpack" "$out/restored"
cmp drawing.png "$out/restored/drawing.png"
~~~

The final `cmp` succeeds silently when the restored file is byte-identical. For SHC, `shc info` checks structure and checksums. `shc verify` also decodes and checks the pixels. The `shpack` option `--max --budget 60` allows 60 seconds for additional trials. Encoding, verification and a trial already underway can take longer. Run `shc --formats` or `shpack --formats` for supported still images and `--limits` for the memory budget.

### Nested legacy archives

An existing .shc or .shpack can go inside another .shpack. In Archive, choose **新建归档** and select the inner archive. Dropping a single .shpack on the window opens it for inspection. Extract each level separately. The outer archive stores the inner package as a file, so compression gains may be small. Verify the inner package separately if you need to check its contents.

Continue the example above to store both outputs in a new archive.

~~~sh
shpack pack "$out/collection.shpack" "$out/art.shpack" "$out/drawing.shc"
shpack unpack "$out/collection.shpack" "$out/level1"
cmp "$out/art.shpack" "$out/level1/art.shpack"
shpack verify "$out/level1/art.shpack"
shpack unpack "$out/level1/art.shpack" "$out/level2"
cmp drawing.png "$out/level2/drawing.png"
~~~

</details>

## Development and notices

The [Windows](src/frontends/windows) and [macOS](src/frontends/macos) frontends each have CLI and GUI entry points. [Linux](src/frontends/linux) has a CLI entry point. The [engine](src/engine) groups image codecs, archive handling, GPU backends and platform services. The [test suites](tests) exercise these components and their integration.

Anyone with a GitHub account can [fork Mica](https://github.com/TianQijia/Mica/fork) and propose changes through a pull request. No invitation is needed. See the [contribution guide](CONTRIBUTING.md), [code of conduct](CODE_OF_CONDUCT.md) and [private security reporting instructions](SECURITY.md).

[Build and test](docs/BUILD.md) · [Architecture](docs/ARCHITECTURE.md) · [Benchmarks](docs/BENCHMARK.md) · [Release process](docs/RELEASING.md) · [Changelog](CHANGELOG.md)

Mica’s own source code is available under the [MIT License](LICENSE). Keep the copyright and permission notices with copies or substantial portions. Development included AI assistance from OpenAI Codex. See [third-party terms](THIRD-PARTY.md) and [references, model weights and training data](docs/PROVENANCE.md) for separately credited work and the limits of the available records.

This software is based in part on the work of the Independent JPEG Group.
