<img src="assets/stamp.svg" width="56" alt="Mica seal">

# Mica

[中文安装与使用](README.zh-CN.md) · [Download latest release](https://github.com/TianQijia/Mica/releases/latest) · [Build from source](docs/BUILD.md) · [QOI benchmark](#qoi-benchmark)

Mica is a pair of offline tools for lossless images and archives on macOS and Windows. Open a single image in **Mica Studio**, or use **Mica Archive** to keep the original file bytes, filenames and folder tree. Both have command-line tools.

| Goal | Choose | What comes back |
|---|---|---|
| Compress and browse images | Studio 1.5 · <code>shc</code> | A PNG with the same decoded RGB or RGBA pixels and dimensions, including RGB under fully transparent pixels |
| Preserve the exact original files | Archive 1.4 · <code>shpack</code> | The original bytes and relative paths, including embedded EXIF and ICC data, checked with SHA-256 |
| Read pixels from a native application | [C decoder 1.3](src/decoder/shc.h) | RGB8 or straight RGBA8 in caller-provided memory |

**Choose Archive for backups.** Studio saves decoded pixels to .shc and omits the original container, metadata and color profile. Re-encoding a JPEG as SHC cannot recover detail already lost in the JPEG. Keep the original files and a compatible decoder until you have verified your round trip.

## Windows x64 and x86

See [Windows setup, GPU selection and local builds](docs/WINDOWS.md). Choose x64 on a 64-bit PC or x86 for a 32-bit process. Extract the whole ZIP and keep the CLIs next to the two applications. Direct3D 11 supports NVIDIA and Intel hardware. Use `.\shc.exe --devices` to check the available adapters. The decoder SDK runs on the CPU.

## macOS downloads

**Apple silicon · macOS 26 or later.** The GUI labels, built-in help and most runtime messages are in Simplified Chinese. This guide includes the labels to look for. Prebuilt tools require no Homebrew, Python or network connection at runtime.

Open the [latest release](https://github.com/TianQijia/Mica/releases/latest) and choose a file under **Assets**. The asterisk stands for the version and platform.

| Download | Contents |
|---|---|
| `Mica-Studio-*.zip` | Image viewer, encoder and decoder |
| `Mica-Archive-*.zip` | Create, inspect, optimize and extract .shpack files |
| `Mica-*.pkg` | Installs the two GUI apps in /Applications. Leaves your shell settings unchanged |
| `Mica-CLI-*.zip` | Native shc and shpack executables with third-party notices |
| `SHA256SUMS.txt` | SHA-256 hashes for the four downloads |

**Signing status.** The apps and executables are ad hoc signed. The PKG is unsigned. This release has no Developer ID signature or Apple notarization. Gatekeeper may block downloaded software. Check the [Apple guidance](https://support.apple.com/en-us/102445) and use a local [source build](docs/BUILD.md) if needed. Use the checksum to check file integrity. Publisher identity requires a trusted signature.

## Install and use the GUI

1. Download the desired app ZIP and expand it in Finder. Drag the entire **Mica Studio.app** or **Mica Archive.app** to Applications. To install both, you can instead use the combined PKG and follow Installer. Choose one installation method.
2. In **Studio**, drop a still image onto the window or press ⌘O. Keep **自动选优** (Auto) or choose a codec and click **压缩为 SHC…** to save. Open a .shc and click **还原为 PNG…** to export. Arrow keys and the left thumbnail strip navigate the folder.
3. In **Archive**, drop a folder onto the window or choose **新建归档**. Select **智能均衡** for everyday use and save a new .shpack. Open the package and use **校验** to verify, **提取此项** to extract a selection, or **全部解压** to restore the full tree. **优化** writes a separate archive and keeps the original.

### JPEG XL and WebP

Open a single-frame 8-bit **.jxl** or **.webp** in either app or CLI. Studio offers lossless JPEG XL and WebP in **压缩方式**. In Archive choose **像素编码** when creating or optimizing a package. These settings control the image stream inside `.shc` or `.shpack`. Studio exports PNG, while Archive restores the exact original files, including images it stores as ordinary data.

| Setting | Studio · `shc pack MODE` | Archive · `shpack pack --codec MODE` |
|---|---|---|
| Automatic | `auto` (default) | `auto` (default) |
| JPEG XL, fastest / balanced / compact | `jxl1` / `jxl` / `jxl7` | `jxl1` / `jxl` / `jxl7` |
| WebP lossless z4, up to 16,383 px per side | `webp` | `webp` |
| FUS1 / SPD1 | `fusion` / `speed` | `fusion` / `speed` |

Studio samples up to 65,536 pixels with FUS1, JPEG XL e1/e3 and WebP. Among verified samples within 2% of the smallest, it picks the fastest encoder. The estimate can differ from the full-image result. Archive’s balanced mode reuses sample decisions for similar inputs and checks the final cost of preserving the original file. `--fast` skips image transcoding. `--max` can try additional encoders, including e7, within a time budget.

**Compatibility.** Existing files still open. New JXL1 and WBP1 streams require Studio 1.5, libshc 1.3 or Archive 1.4 for their respective formats. To share a single image with an older reader, use `shc pack fusion`. To repackage for an older Archive, extract the originals and create a fresh package with `--fast`.

## Install the CLI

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

Run from a directory containing a file named drawing.png. These commands create a fresh output directory and leave your input unchanged.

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
- Existing output paths are refused. New archives skip Finder's .DS_Store files. Optimization retains all existing entries. Archive preserves basic file and directory permissions, empty directories and relative names. Symlinks, file timestamps, ACLs, extended attributes and resource forks are outside its scope.
- Default packing balances size and time. Use **--fast** to skip ordinary image transcoding, or **--max --budget 60** to spend up to 60 seconds on additional trials. A running trial may finish after this budget. Normal processing and verification take additional time.
- Run **shc --formats** or **shpack --formats** to list the shared still-image formats. **--limits** reports the current memory budget. With enough memory, both tools handle 16K UHD and 16,384 × 16,384 images. Bounds are 32,768 per side, 268,435,456 total pixels and 512 MiB per input image. Archive can keep larger files as ordinary data. Use a current reader for large images.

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

## QOI benchmark

Mica uses the public [QOI Benchmark Suite](https://qoiformat.org/benchmark/) for image comparisons. The [source tar](https://qoiformat.org/benchmark/qoi_benchmark_suite.tar) contains 2,848 PNG files in 13 groups including photos, icons, screenshots and textures. [Reproduce the measurements](docs/BENCHMARK.md) with the same image list and SHA-256 on each Mac. Studio measures lossless pixels. Archive measures complete files and their directory tree.

## Development and notices

Anyone with a GitHub account can [fork Mica](https://github.com/TianQijia/Mica/fork) and propose changes through a pull request. No invitation is needed. See the [contribution guide](CONTRIBUTING.md), [code of conduct](CODE_OF_CONDUCT.md) and [private security reporting instructions](SECURITY.md).

[Build and test](docs/BUILD.md) · [Architecture](docs/ARCHITECTURE.md) · [Benchmarks](docs/BENCHMARK.md) · [Release process](docs/RELEASING.md) · [Changelog](CHANGELOG.md)

Mica’s own source code is available under the [MIT License](LICENSE). Keep the copyright and permission notices with copies or substantial portions. Development included AI assistance from OpenAI Codex. See [third-party terms](THIRD-PARTY.md) and [references, model weights and training data](docs/PROVENANCE.md) for separately credited work and the limits of the available records.

This software is based in part on the work of the Independent JPEG Group.
