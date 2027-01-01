<img src="assets/mica-studio.svg" width="56" alt="Mica Studio"> <img src="assets/mica-archive.svg" width="56" alt="Mica Archive">

# Mica

Source builds include the [unified `mica` CLI](docs/MICA-CLI.md) and
[C++ viewer API](docs/MICA-VIEWER.md). Use `mica pack photo.gsc photo.png`
to preserve an original, or `mica pack photos.gsa photos/` for an archive.

[中文安装与使用](README.zh-CN.md) · [Download latest release](https://github.com/TianQijia/Mica/releases/latest) · [Build from source](docs/BUILD.md) · [QOI benchmark](benchmark/)

Mica is a pair of offline tools for lossless images and archives on macOS and Windows, with source-built command lines also available on Linux x86-64. Open a single image in **Mica Studio**, or use **Mica Archive** to keep the original file bytes, filenames and folder tree. Both have command-line tools.

| Goal | Choose | What comes back |
|---|---|---|
| Compress and browse images | Studio 1.6 · <code>shc</code> | A PNG with the same decoded RGB or RGBA pixels and dimensions, including RGB under fully transparent pixels |
| Preserve the exact original files | Archive 1.7 · <code>shpack</code> | The original bytes and relative paths, including embedded EXIF and ICC data, checked with SHA-256 |
| Read pixels from a native application | [C decoder 1.3](src/decoder/shc.h) | RGB8 or straight RGBA8 in caller-provided memory |

**Choose Archive for backups.** Studio saves decoded pixels to .shc and omits the original container, metadata and color profile. Re-encoding a JPEG as SHC cannot recover detail already lost in the JPEG. Keep the original files and a compatible decoder until you have verified your round trip.

**Second-generation native CLI (source build).** macOS Apple silicon (CPU, [Metal](docs/METAL.md#english)), Windows x64 (CPU, [CUDA](docs/CUDA.md)), and Linux x86-64 (CPU, CUDA) share GSC1 and GSA1. Native CPU SPD2 implements the same image predictors and entropy formats; CUDA needs a compatible NVIDIA driver, not a CUDA Toolkit at runtime. `shc devices` / `shpack devices` reports available backends; use `--backend auto|cpu|metal|cuda` (or `MICA_GPU`) for GSC1/GSA1. `shc pack gsc1` preserves the source file by default; add `--pixels` for PNG pixel mode. `shpack pack --backend cpu out.gsa folder` creates a byte-exact archive. `--fast` favors speed. [Build, package and validate the native CLI](docs/CROSS_PLATFORM_VALIDATION.md). Existing v1.3.0 published packages and first-generation SHC/SHPACK command syntax remain unchanged; no Linux GUI is included.

## Downloads

Choose a file under **Assets** on the [latest release](https://github.com/TianQijia/Mica/releases/latest). All prebuilt tools work offline. The GUI and most runtime messages are in Simplified Chinese.

| System | File | Contents |
|---|---|---|
| Windows 10 (1903+) or 11, x64 | `Mica-*-Windows-x64.zip` | Recommended. Studio, Archive, both CLIs and the 64-bit C decoder SDK |
| Windows 10 (1903+) or 11, x86 with SSE2 | `Mica-*-Windows-x86.zip` | Both apps and CLIs with the 32-bit C decoder SDK |
| Apple silicon, macOS 26+ | `Mica-*-macOS-arm64.pkg` | Combined installer for both apps |
| Apple silicon, macOS 26+ | `Mica-Studio-*.zip` or `Mica-Archive-*.zip` | Individual apps |
| Apple silicon, macOS 26+ | `Mica-CLI-*.zip` | Standalone shc and shpack with third-party notices |

**Windows** users should extract the whole ZIP. Open `Mica Studio.exe` or `Mica Archive.exe`. Both ZIPs include the command-line tools `shc.exe` and `shpack.exe`. Keep them next to the apps. Run `.\shc.exe --devices` in PowerShell to list adapters. See [Windows usage and builds](docs/WINDOWS.md).

**Integrity and signing.** `SHA256SUMS.txt` covers all six packages. Windows executables and the Mac PKG are unsigned. Mac apps and executables use ad hoc signatures without Apple notarization. Checksums verify file contents only. See [Apple guidance](https://support.apple.com/en-us/102445) for Gatekeeper messages, or [build from source](docs/BUILD.md).

## Use the macOS apps

1. Download the desired app ZIP and expand it in Finder. Drag the entire **Mica Studio.app** or **Mica Archive.app** to Applications. To install both, you can instead use the combined PKG and follow Installer. Choose one installation method.
2. In **Studio**, drop a still image onto the window or press ⌘O. Keep **自动选优** (Auto) or choose a codec and click **压缩为 SHC…** to save. Open a .shc and click **还原为 PNG…** to export. Arrow keys and the left thumbnail strip navigate the folder.
3. In **Archive**, drop a folder onto the window or choose **新建归档**. Select **智能均衡** for everyday use and save a new .shpack. Open the package and use **校验** to verify, **提取此项** to extract a selection, or **全部解压** to restore the full tree. **优化** writes a separate archive and keeps the original.

## Choosing a codec

Studio and Archive share 26 choices. [Windows](benchmark/2026-12-30-windows-x64-rtx5060/menu.md) and [Mac](benchmark/2026-12-30-macos-m4/menu.md) each use their own QOI measurements. Windows x86, x64 and all adapters share the Windows x64 results. Higher is better for size, encoding speed and decoding speed, with FUS1 set to 100. ◆ marks the platform’s Pareto frontier on 2,843 images. An asterisk marks a 13-image sample. A dash indicates Auto or no local measurement. [Compare both platforms](benchmark/summary.md).

TUR1, SPD1, dual selection, JPEG XL and WebP run on the CPU. MGD1, HUE1 and VIV1 use GPU training. PYM1 and PYF1 offer both CPU and GPU implementations. CPU-only systems have 21 options. Archive supports GPU assistance for cross-image differences and optional Zstandard matching. Archives can be decoded on the CPU.

### Pixel codecs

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

**Archive concurrency.** In Mica Archive, choose 并发任务 on macOS or 并发 on Windows. Auto uses half the logical CPU count, rounded down and clamped to 1–6. Choose 1–8 to set the file task limit for packing, optimizing, verifying and extracting. The equivalent CLI option is `--jobs N`. Internal codec threads can raise the process thread count. For independent CPU packing, choose Balanced and check 独立 CPU. This disables cross-image references and selects CPU processing. The default keeps cross-image search. For a repeatable codec use `shpack pack --cpu --jobs 5 --independent --codec speed out.shpack folder`. Studio and `shc` handle one image at a time.

**Compatibility.** Existing files still open. New streams such as TUR1 and QCH1 require Archive 1.6 even when wrapped in IMG1. New JXL1 and WBP1 streams require Studio 1.5, libshc 1.3 or Archive 1.4 for their respective formats. To share a single image with an older reader, use `shc pack fusion`. To repackage for an older Archive, extract the originals and create a fresh package with `shpack pack --fast`. Optimizing a package can retain its existing streams.

To try cross-image compression after an independent pack, run `shpack optimize --cpu --jobs 5 --cross-image out.shpack optimized.shpack`. The output keeps the original archive bytes if the second pass saves no space. Choose a new output name for each run.

## Install the macOS CLI

Download the CLI ZIP and SHA256SUMS.txt to Downloads. From Terminal, verify the ZIP and install the two executables for your own account. Keep the original ZIP for the checksum step. The commands extract it into a fresh temporary directory.

~~~sh
cd "$HOME/Downloads"
cli="$(awk '$2 ~ /^Mica-CLI-[0-9][A-Za-z0-9.-]*-macOS-arm64[.]zip$/ {print $2; exit}' SHA256SUMS.txt)"
test -n "$cli" && grep -F "  $cli" SHA256SUMS.txt | shasum -a 256 -c -
~~~

Continue only if the check prints OK.

~~~sh
stage="$(mktemp -d)"
ditto -x -k "$cli" "$stage"
mkdir -p "$HOME/.local/mica/bin"
install -m 755 "$stage/Mica-CLI/shc" "$stage/Mica-CLI/shpack" "$HOME/.local/mica/bin/"
for doc in LICENSE.txt THIRD-PARTY.txt PROVENANCE.md; do
  if [ -f "$stage/Mica-CLI/$doc" ]; then cp "$stage/Mica-CLI/$doc" "$HOME/.local/mica/"; fi
done
export PATH="$HOME/.local/mica/bin:$PATH"
shc --version
shpack --version
~~~

For future zsh sessions, add the export line above once to ~/.zshrc. If you installed the GUI apps or ran `make build`, a second option is to run [scripts/install-cli.sh](scripts/install-cli.sh) from a checkout. It creates launchers in ~/.local/bin, looking for installed apps before local builds. Keep those apps in place and add ~/.local/bin to your PATH. Choose either the standalone binaries or the launchers.

## First round trip

For Windows, use the [PowerShell examples](docs/WINDOWS.md). On macOS, run these commands from a directory containing drawing.png. These commands create a fresh output directory and leave your input unchanged.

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

- The last command succeeds silently when the two files are byte-identical. For a folder, supply its path in place of drawing.png to shpack pack. A single input folder contributes its contents as the archive root.
- **shc info** checks the SHC structure and file checksums without decoding pixels. **shc verify** also decodes and checks every color and alpha sample.
- Existing output paths are refused. New archives skip Finder's .DS_Store files. Optimization retains all existing entries. Archive preserves empty directories and relative names. macOS retains basic permission bits, while Windows maps the read-only attribute. Symlinks, file timestamps, ACLs, extended attributes and resource forks are outside its scope.
- **--max --budget 60** allows 60 seconds for additional trials. A running trial may finish after this budget. Normal processing and verification take additional time.
- Run **shc --formats** or **shpack --formats** to list the shared still-image formats. **--limits** reports the current memory budget. With enough memory, Windows x64 and Apple silicon support 16K UHD and 16,384 × 16,384 images. Limits are 32,768 pixels per side, 268,435,456 total pixels and 512 MiB per input image. The x86 image budget is capped at 1,024 MiB and permits fewer pixels. Archive can keep larger files as ordinary data.

For example, to give Studio a WebP image and try JPEG XL e3, or to use WebP inside an archive of a drawing, run the following with your own inputs. Both commands create new files.

~~~sh
shc pack jxl photo.webp "$out/photo.shc"
shpack pack --codec webp "$out/sketch.shpack" sketch.bmp
shpack info "$out/sketch.shpack"
~~~

## Nested archives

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

## Development and notices

The [Windows](src/frontends/windows) and [macOS](src/frontends/macos) frontends each have CLI and GUI entry points. The [engine](src/engine) groups image codecs, archive handling, GPU backends and platform services. The [test suites](tests) exercise these components and their integration.

Anyone with a GitHub account can [fork Mica](https://github.com/TianQijia/Mica/fork) and propose changes through a pull request. No invitation is needed. See the [contribution guide](CONTRIBUTING.md), [code of conduct](CODE_OF_CONDUCT.md) and [private security reporting instructions](SECURITY.md).

[Build and test](docs/BUILD.md) · [Architecture](docs/ARCHITECTURE.md) · [Benchmarks](docs/BENCHMARK.md) · [Release process](docs/RELEASING.md) · [Changelog](CHANGELOG.md)

Mica’s own source code is available under the [MIT License](LICENSE). Keep the copyright and permission notices with copies or substantial portions. Development included AI assistance from OpenAI Codex. See [third-party terms](THIRD-PARTY.md) and [references, model weights and training data](docs/PROVENANCE.md) for separately credited work and the limits of the available records.

This software is based in part on the work of the Independent JPEG Group.
