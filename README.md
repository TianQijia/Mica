<img src="assets/stamp.svg" width="56" alt="Mica seal">

# Mica

[中文安装与使用](README.zh-CN.md) · [Download v1.0.1](https://github.com/TianQijia/Mica/releases/tag/v1.0.1) · [Build from source](docs/BUILD.md)

Mica is a pair of offline Mac tools for lossless images and archives. Open a single image in **Mica Studio**, or use **Mica Archive** to keep the original file bytes, filenames and folder tree. Each app runs independently. There is also a standalone command-line download.

| Goal | Choose | What comes back |
|---|---|---|
| Compress and browse images | Studio 1.4 · <code>shc</code> | A PNG with the same decoded RGB or RGBA pixels and dimensions, including RGB under fully transparent pixels |
| Preserve the exact original files | Archive 1.3 · <code>shpack</code> | The original bytes and relative paths, including embedded EXIF and ICC data, checked with SHA-256 |
| Read pixels from a native application | [C decoder 1.2](src/decoder/shc.h) | RGB8 or straight RGBA8 in caller-provided memory |

**Choose Archive for backups.** Studio saves decoded pixels to .shc and omits the original container, metadata and color profile. Re-encoding a JPEG as SHC cannot recover detail already lost in the JPEG. Keep the original files and a compatible decoder until you have verified your round trip.

## Downloads

**Apple silicon · macOS 26 or later.** The GUI labels, built-in help and most runtime messages are in Simplified Chinese. This guide includes the labels to look for. Prebuilt tools require no Homebrew, Python or network connection at runtime.

| Download | Contents |
|---|---|
| [Mica Studio](https://github.com/TianQijia/Mica/releases/download/v1.0.1/Mica-Studio-1.4-macOS-arm64.zip) | Image viewer, encoder and decoder |
| [Mica Archive](https://github.com/TianQijia/Mica/releases/download/v1.0.1/Mica-Archive-1.3-macOS-arm64.zip) | Create, inspect, optimize and extract .shpack files |
| [Both apps in one PKG](https://github.com/TianQijia/Mica/releases/download/v1.0.1/Mica-1.0.1-macOS-arm64.pkg) | Installs the two GUI apps in /Applications. Leaves your shell settings unchanged |
| [Standalone CLI](https://github.com/TianQijia/Mica/releases/download/v1.0.1/Mica-CLI-1.0.1-macOS-arm64.zip) | Native shc and shpack executables with third-party notices |
| [SHA256SUMS.txt](https://github.com/TianQijia/Mica/releases/download/v1.0.1/SHA256SUMS.txt) | SHA-256 hashes for the four downloads |

**Signing status.** The apps and executables are ad hoc signed. The PKG is unsigned. This release has no Developer ID signature or Apple notarization. Gatekeeper may block downloaded software. Check the [Apple guidance](https://support.apple.com/en-us/102445) and use a local [source build](docs/BUILD.md) if needed. Use the checksum to check file integrity. Publisher identity requires a trusted signature.

## Install and use the GUI

1. Download the desired app ZIP and expand it in Finder. Drag the entire **Mica Studio.app** or **Mica Archive.app** to Applications. To install both, you can instead use the combined PKG and follow Installer. Choose one installation method.
2. In **Studio**, drop a still image onto the window or press ⌘O. Keep the default FUS1 mode and click **压缩为 SHC…** to save. Open a .shc and click **还原为 PNG…** to export. Arrow keys and the left thumbnail strip navigate the folder.
3. In **Archive**, drop a folder onto the window or choose **新建归档**. Select **智能均衡** for everyday use and save a new .shpack. Open the package and use **校验** to verify, **提取此项** to extract a selection, or **全部解压** to restore the full tree. **优化** writes a separate archive and keeps the original.

## Install the CLI

Download the CLI ZIP and SHA256SUMS.txt to Downloads. From Terminal, verify the ZIP and install the two executables for your own account. Keep the original ZIP for the checksum step. The commands extract it into a fresh temporary directory.

~~~sh
cd "$HOME/Downloads"
grep '  Mica-CLI-1.0.1-macOS-arm64.zip$' SHA256SUMS.txt | shasum -a 256 -c -
~~~

Continue only if the check prints OK.

~~~sh
stage="$(mktemp -d)"
ditto -x -k Mica-CLI-1.0.1-macOS-arm64.zip "$stage"
mkdir -p "$HOME/.local/mica/bin"
install -m 755 "$stage/Mica-CLI/shc" "$stage/Mica-CLI/shpack" "$HOME/.local/mica/bin/"
cp "$stage/Mica-CLI/"{LICENSE.txt,THIRD-PARTY.txt,PROVENANCE.md} "$HOME/.local/mica/"
export PATH="$HOME/.local/mica/bin:$PATH"
shc --version
shpack --version
~~~

For future zsh sessions, add the export line above once to ~/.zshrc. If you already installed the GUI apps, a second option is to run [scripts/install-cli.sh](scripts/install-cli.sh) from a checkout. It creates launchers in ~/.local/bin that use the installed apps. Keep those apps in place and add ~/.local/bin to your PATH. Choose either the standalone binaries or the launchers.

## First round trip

Run from a directory containing a file named drawing.png. These commands create a fresh output directory and leave your input unchanged.

~~~sh
out="$(mktemp -d)"
shc pack fusion drawing.png "$out/drawing.shc"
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
- Existing output paths are refused. New archives skip Finder's .DS_Store files. Optimization retains all existing entries. Archive preserves basic file permissions, empty directories and relative names. Symlinks, file timestamps, ACLs, extended attributes and resource forks are outside its scope.
- Default packing balances size and time. Use **--fast** to skip ordinary image transcoding, or **--max --budget 60** to spend up to 60 seconds on additional trials. A running trial may finish after this budget. Normal processing and verification take additional time.
- Run **shc --formats** or **shpack --formats** to list the shared still-image formats. **--limits** reports the current memory budget. With enough memory, both tools handle 16K UHD and 16,384 × 16,384 images. Bounds are 32,768 per side, 268,435,456 total pixels and 512 MiB per input image. Archive can keep larger files as ordinary data. Use a current reader for large images.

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

**Languages by source bytes · v1.0.1**

C++ 60.74% · Objective-C++ 29.64% · Python 6.02% · Shell 3.02% · C 0.52% · Makefile 0.05%

The codecs are primarily C++. AppKit, Image I/O and Metal integration use Objective-C++. Python and Shell support tests and packaging. [Current language byte counts](https://api.github.com/repos/TianQijia/Mica/languages)

Anyone with a GitHub account can [fork Mica](https://github.com/TianQijia/Mica/fork) and propose changes through a pull request. No invitation is needed. See the [contribution guide](CONTRIBUTING.md), [code of conduct](CODE_OF_CONDUCT.md) and [private security reporting instructions](SECURITY.md).

[Build and test](docs/BUILD.md) · [Architecture](docs/ARCHITECTURE.md) · [Benchmarks](docs/BENCHMARK.md) · [Release process](docs/RELEASING.md) · [Changelog](CHANGELOG.md)

Mica’s own source code is available under the [MIT License](LICENSE). Keep the copyright and permission notices with copies or substantial portions. Development included AI assistance from OpenAI Codex. See [third-party terms](THIRD-PARTY.md) and [references, model weights and training data](docs/PROVENANCE.md) for separately credited work and the limits of the available records.

This software is based in part on the work of the Independent JPEG Group.
