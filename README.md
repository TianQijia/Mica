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

**Mica 1.1.0 · Apple M4 · 32 GiB · macOS 26.5.2 · one pass**

The [QOI Benchmark Suite](https://qoiformat.org/benchmark/) is our standard image corpus. Its [source tar](https://qoiformat.org/benchmark/qoi_benchmark_suite.tar) contains 2,848 PNGs in 13 groups. The lossless image and archive tests use the same **2,843 images** (1,278,278,638 pixels). We excluded three files with invalid endings or checksums, one 16-bit image and one image too tall for WebP.

**bpp** is total output bits divided by total pixels. Lower means less space. **H₀** is the zero-order entropy of the output bytes in bits per byte. It describes byte frequencies and does not rank compression quality.

### Lossless images

Mean time per image in each codec’s native memory layout. All 14 lossless modes reproduced every pixel, including hidden RGB. Studio entries are limited to the nine modes on its earlier illustration frontier. Standard formats use complete files. Studio rows include SHC headers, checksums and alpha. **◆** marks the Pareto frontier for total size, mean encode time and mean decode time in this run. Close times may change across runs.

| Format or SHC mode | Encode ms | Decode ms | KiB/image | Total MiB | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|
| PNG · libpng | 52.029 | 2.671 | 383.28 | 1,064.12 | 6.983 | 7.99393 |
| ◆ JPEG XL e1 | 0.554 | 1.873 | 341.49 | 948.09 | 6.222 | 7.89824 |
| ◆ JPEG XL e3 | 10.982 | 5.663 | 288.41 | 800.74 | 5.255 | 7.99983 |
| ◆ JPEG XL e7 | 68.650 | 9.028 | 253.39 | 703.52 | 4.617 | 7.99967 |
| ◆ WebP z4 | 83.210 | 3.424 | 273.42 | 759.12 | 4.982 | 7.99596 |
| ◆ VIV1 | 12.016 | 8.393 | 259.52 | 720.52 | 4.728 | 7.99393 |
| ◆ HUE1 | 11.888 | 8.486 | 258.77 | 718.43 | 4.715 | 7.99380 |
| ◆ MGD1 | 18.566 | 11.558 | 254.30 | 706.04 | 4.633 | 7.99393 |
| ◆ TUR1 | 9.893 | 9.020 | 261.16 | 725.07 | 4.758 | 7.99990 |
| QCH1 Fast | 53.050 | 52.002 | 255.55 | 709.51 | 4.656 | 7.99988 |
| ◆ QCH1 Balanced | 108.487 | 108.543 | 251.01 | 696.89 | 4.573 | 7.99989 |
| QCH1 Fine | 234.052 | 234.858 | 248.61 | 690.23 | 4.530 | 7.99989 |
| ◆ SHC Archive | 198.178 | 182.986 | 242.67 | 673.75 | 4.421 | 7.99990 |
| CHR1 | 975.462 | 963.863 | 245.69 | 682.13 | 4.476 | 7.99990 |

**When size is close.** JPEG XL e7 and MGD1 finished within 0.36% of one another. MGD1 encoded 3.70× as fast, while JPEG XL e7 decoded 1.28× as fast. The smallest overall was Studio’s single-image `archive` mode. It stored 1,500 images as QCH1 Fine and 1,343 as FUS1.

### Ordinary JPEG · lossy reference

These rows cover the same **2,127 opaque images**. JPEG quality 75 with 4:2:0 subsampling reached 32.79 dB RGB PSNR. It is excluded from the lossless comparison.

| Format or SHC mode | Encode ms | Decode ms | KiB/image | Total MiB | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|
| JPEG Q75 · 4:2:0 | 0.567 | 0.574 | 49.61 | 103.05 | 1.054 | 7.95404 |
| PNG · libpng | 48.488 | 2.463 | 373.40 | 775.62 | 7.932 | 7.99129 |
| JPEG XL e3 | 9.144 | 4.550 | 285.69 | 593.43 | 6.069 | 7.99983 |
| WebP z4 | 72.853 | 3.285 | 271.46 | 563.86 | 5.766 | 7.99536 |
| TUR1 | 8.703 | 8.620 | 258.48 | 536.91 | 5.491 | 7.99995 |
| MGD1 | 18.164 | 11.502 | 254.04 | 527.67 | 5.396 | 7.99434 |

### Mica Archive · byte-exact SHPACK

The original PNGs total **1,076.56 MiB**. Each mode packed one folder tree. After extraction, all 2,843 file paths and SHA-256 hashes matched the originals. The sizes include the index and footer. Times include CLI startup, I/O and built-in checks, with five image tasks. Per-image times divide wall time by file count.

| SHPACK mode | Pack / unpack s | Pack / unpack ms per file | KiB/file | MiB | Saved | bpp | H₀ |
|---|---:|---:|---:|---:|---:|---:|---:|
| Fast | 1.77 / 1.13 | 0.621 / 0.396 | 385.26 | 1,069.63 | 0.64% | 7.019 | 7.99464 |
| Balanced | 181.64 / 107.36 | 63.889 / 37.761 | 315.01 | 874.58 | 18.76% | 5.739 | 7.99476 |
| Maximum · 60 s extra trials | 239.71 / 108.30 | 84.315 / 38.093 | 308.73 | 857.15 | 20.38% | 5.625 | 7.99489 |

[Reproduce on another Mac](docs/BENCHMARK.md) · [Image results and P95](docs/benchmarks/qoi-m4-images.csv) · [All groups](docs/benchmarks/qoi-m4-groups.csv) · [Archive results](docs/benchmarks/qoi-m4-archive.csv)

## Development and notices

Anyone with a GitHub account can [fork Mica](https://github.com/TianQijia/Mica/fork) and propose changes through a pull request. No invitation is needed. See the [contribution guide](CONTRIBUTING.md), [code of conduct](CODE_OF_CONDUCT.md) and [private security reporting instructions](SECURITY.md).

[Build and test](docs/BUILD.md) · [Architecture](docs/ARCHITECTURE.md) · [Benchmarks](docs/BENCHMARK.md) · [Release process](docs/RELEASING.md) · [Changelog](CHANGELOG.md)

Mica’s own source code is available under the [MIT License](LICENSE). Keep the copyright and permission notices with copies or substantial portions. Development included AI assistance from OpenAI Codex. See [third-party terms](THIRD-PARTY.md) and [references, model weights and training data](docs/PROVENANCE.md) for separately credited work and the limits of the available records.

This software is based in part on the work of the Independent JPEG Group.
