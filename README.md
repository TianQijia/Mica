<img src="assets/mica-archive.svg" width="56" alt="Mica">

# Mica 2.0.0

[简体中文](README.zh-CN.md) · [Releases](https://github.com/TianQijia/Mica/releases) · [CLI Reference](docs/MICA-CLI.md) · [Architecture](docs/ARCHITECTURE.md) · [Build from Source](docs/BUILD.md)

Mica is an offline file archiver, lossless image compressor, and desktop archive browser for Windows, Apple silicon macOS, and Linux x86-64.

In the default original-file mode, Mica restores **the exact source bytes** and checks their SHA-256 digest. For supported images it can compress the pixels separately and record how to reconstruct the original container. For example, a PNG recipe preserves the original DEFLATE stream and chunk boundaries. Savings depend on the input.

All three backends—**SPD2 CPU**, **Apple Metal**, and **NVIDIA CUDA**—read and write identical `GSC1` (single-image) and `GSA1` (archive) formats.

## Preservation Modes

Always choose the mode matching your recovery requirement before deleting any source files:

| Mode | Command / Input | What Is Restored | Typical Use Case |
|---|---|---|---|
| **Byte-exact single image** (default `.gsc`) | `mica pack photo.gsc photo.png` | Every byte of the original file, including chunks, EXIF, ICC profile, and padding | Compressing standalone PNG, BMP, TIFF, or JPEG originals while preserving file hashes |
| **Byte-exact directory & mixed archive** (`.gsa`) | `mica pack backup.gsa project/` | Exact file bytes, relative directory structure, empty folders, and basic read-only/executable permissions | Archiving mixed datasets of images, documents, code, and pre-compressed media |
| **Pixel-lossless PNG** (`--pixels`) | `mica pack --pixels view.gsc photo.png` | Decoded 8-bit straight RGB/RGBA pixels (including RGB under `alpha = 0`) and safe ancillary PNG chunks | Minimizing storage when only pixel fidelity matters; **original file bytes and hashes cannot be recovered** |

> **Data integrity notice:** Keep your original files until you have run `mica verify` (or **Verify / 校验** in the desktop app) and tested restoration. `mica inspect`, `mica list`, and opening an archive or image header in the viewer do **not** verify full file payloads.

## Technical Highlights & When to Use Mica

- **Format-aware byte-exact image reconstruction:**
  - **PNG (`GPB1` / `MPR1`):** Inflates `IDAT`, separates scanline filters, compresses pixel channels, and records only differences against a deterministic LZ77 token predictor to replay the exact original `DEFLATE` bitstream and chunk boundaries.
  - **Uncompressed BMP (`BMP1`) & Classic 8-bit Strip TIFF (`TIF1`):** Compresses raw BGR/BGRX or RGB/RGBA rasters while preserving headers, non-monotonic strip layouts, row padding, and trailing bytes.
  - **Baseline JPEG (`JER1`, CPU):** Reversibly transcodes Huffman scans with context-modeled range coding without IDCT or re-quantization (enabled by default for standalone `.gsc`, opt-in via `--cpu-jpeg` for `.gsa`).
- **Smart mixed-archive routing (`.gsa`):** Recognizes already-compressed formats (JPEG, WebP, AVIF, HEIC, MP4, ZIP, Zstd, 7z, audio) by file signature and stores them directly (`CPU-STORE`) without wasted compression trials. Compressible documents and code use bounded `CPU-ZSTD` blocks without initializing a GPU context.
- **In-memory desktop browsing:** **Mica Viewer** (Windows) and **Mica** (macOS) browse `.gsa` archives, preview images directly in memory without temporary disk extraction, and extract multiple checked files or folders in one atomic stage-and-commit pass.
- **Atomic output publication:** Every pack and unpack writes to a temporary staging directory on the target volume, verifies checksums (and re-opens newly packed `.gsa` archives for full readback verification), and refuses to overwrite existing files or publish partial outputs on error.

## GPU Acceleration, Limits, and Fallback

Mica supports GPU acceleration for `GSC1` and `GSA1` via **Metal** (Apple silicon, `MTLGPUFamilyApple7+` with Tier 2 argument buffers) and **CUDA** (64-bit Windows and Linux, NVIDIA Compute Capability 7.5+, driver-only runtime without installing CUDA Toolkit).

- **What runs on the GPU:** Spatial prediction, per-image weighted least-squares predictor fitting, 32-way wavefront-interleaved rANS, PNG `DEFLATE` block scanning/inflation/replay, row filtering, TIFF strip gather/scatter, and batched device SHA-256 checks.
- **What stays on the CPU:** File I/O, path normalization, `CPU-ZSTD` / `CPU-STORE` ordinary blocks, `JER1` lossless JPEG entropy transcoding, archive indexing, and atomic file publication. Pure document/media archives never initialize the GPU.
- **Fallback behavior:**
  - `--backend auto` (default) uses Metal or CUDA when available and falls back to the multi-threaded `SPD2 CPU` backend **only** if no compatible GPU/driver can be initialized.
  - Once a GPU backend starts processing data, runtime device or checksum errors abort the operation cleanly rather than silently switching backends.
  - Explicit `--backend cuda` or `--backend metal` fails immediately if the requested device is unavailable.
- **Batch & memory bounds:** In a `.gsa` archive, each `GPB1` batch admits up to **32 MiB** of source PNGs and **96 MiB** of filtered scanlines (e.g., an 8K `7680 × 4320` RGBA8 PNG exceeds 96 MiB of scanlines and is stored byte-for-byte via CPU fallback). Device memory budgets default to `min(50% total VRAM, 75% free VRAM)` on CUDA and `50%` of the recommended working set on Metal, and can be lowered with `MICA_CUDA_MEMORY_MIB` or `MICA_METAL_MEMORY_MIB`.

## Platform Matrix & Downloads

Download packages from [GitHub Releases](https://github.com/TianQijia/Mica/releases/tag/v2.0.0) alongside `SHA256SUMS.txt`, and verify the SHA-256 checksum for your filename before running.

| Platform | Release Asset | Included Tools | Backends |
|---|---|---|---|
| Windows 10 (1903+) / 11 x64 | `Mica-2.0.0-Windows-x64.zip` | `Mica Viewer.exe`, `mica.exe`, legacy apps & CLIs, x64 SHC C SDK | SPD2 CPU (plus D3D11 for legacy SHC/SHPACK) |
| Windows 10 (1903+) / 11 x64 (NVIDIA) | `Mica-2.0.0-Windows-x64-CUDA.zip` | Same as Windows x64, with embedded CUDA kernels | CUDA (sm_75+) + SPD2 CPU |
| Windows x86 (SSE2) | `Mica-2.0.0-Windows-x86.zip` | 32-bit Viewer, CLIs, legacy apps, x86 SHC C SDK | SPD2 CPU (32-bit memory budget ≤ 1 GiB) |
| macOS 26+ (Apple silicon) | `Mica-2.0.0-macOS-arm64.zip` / `.pkg` | `Mica.app` with embedded `mica` CLI (`Contents/Helpers/mica`) | Metal + SPD2 CPU |
| macOS 26+ (Apple silicon, CLI) | `Mica-CLI-2.0.0-macOS-arm64.zip` | Standalone `mica`, `shc`, `shpack` | Metal + SPD2 CPU |
| Linux x86-64 (Ubuntu 24.04+ ABI) | `Mica-2.0.0-Linux-x64-CPU-CLI.tar.gz` | Standalone `mica`, `shc`, `shpack` | SPD2 CPU |
| Linux x86-64 (NVIDIA) | `Mica-2.0.0-Linux-x64-CUDA-CLI.tar.gz` | Standalone `mica`, `shc`, `shpack` with embedded CUDA kernels | CUDA (sm_75+) + SPD2 CPU |

**Installation notes:**
- **Signing & UI language:** The desktop interface and status prompts currently use Simplified Chinese. Windows binaries and the macOS `.pkg` are unsigned; macOS apps and CLIs carry ad-hoc signatures without Apple notarization (see [Apple Gatekeeper guidance](https://support.apple.com/en-us/102445)).
- **Windows:** Extract the complete ZIP into a directory and run `Mica Viewer.exe` or `.\mica.exe`. Keep sibling executables and the `decoder/` folder together. See [docs/WINDOWS.md](docs/WINDOWS.md).
- **macOS:** Drag `Mica.app` from the ZIP to Applications or run the `.pkg`. To expose `mica` in your shell from an installed `Mica.app`, run `./scripts/install-cli.sh mica` from a source checkout, or use the standalone CLI ZIP.
- **Linux:** Extract the tarball, inspect `RUNTIME-LIBRARIES.txt` (requires glibc compatible with Ubuntu 24.04, OpenSSL 3, and ICU 74), and run `./mica --version`. See [docs/LINUX.md](docs/LINUX.md).

## Quick Start (CLI)

The examples below assume `mica` is on `PATH` (use `.\mica.exe` in PowerShell or `./mica` in the extracted folder). Output paths must not already exist.

**Argument order:** `mica pack` takes `<OUTPUT> <INPUT...>`. `mica unpack` takes `<INPUT> <OUTPUT> [MEMBERS...]`.

### 1. Check version and available compute backends

~~~sh
mica --version
mica devices
~~~

### 2. Compress and restore a single original image (`.gsc`)

~~~sh
mica pack cover.gsc photos/cover.png
mica inspect --json cover.gsc
mica verify cover.gsc
mica unpack cover.gsc restored-cover.png
~~~

Use `--pixels` when you only need the decoded pixels. The exported PNG can differ in size and file hash from the original.

~~~sh
mica pack --pixels preview.gsc photos/cover.png
mica unpack preview.gsc exported.png
~~~

### 3. Create, verify, and selectively extract an archive (`.gsa`)

~~~sh
# Standard preset with 4 worker threads and progress meter
mica pack --jobs 4 --progress photos.gsa photos/

# Use --fast for quicker trials, or --cpu-jpeg for deeper baseline JPEG compression
mica pack --fast --jobs 4 quick.gsa photos/

# List metadata (no GPU initialization, does not verify payload bytes)
mica list photos.gsa

# Full cryptographic and reconstruction verification
mica verify photos.gsa

# Extract specific case-sensitive entries, or omit names to extract everything
mica unpack photos.gsa selected-out cover.png album
mica unpack photos.gsa full-out
~~~

When packing a single directory (`photos/`), its contents sit at the archive root (`cover.png`, `album/...`). Packing multiple paths preserves each top-level name. For portability, avoid names that differ only in case or Unicode normalization. [Path collision checks](docs/GSA1.md) vary by platform. GSA archives skip `.DS_Store`, reject symbolic links, and do not store filesystem timestamps, ACLs, or extended attributes.

### 4. Batch-convert a directory tree to individual `.gsc` files

~~~sh
mica pack --batch frames-out photos/
mica unpack --batch frames-out restored-photos
~~~

See [docs/MICA-CLI.md](docs/MICA-CLI.md) for `--backend cpu|metal|cuda`, `--json` schemas, and `SHPACK_PROGRESS=1` machine-readable progress streams.

## Desktop App Quick Guide

- **Open & preview:** Drag a `.gsa` or `.gsc` into **Mica Viewer** (Windows) or **Mica** (macOS), or press `Ctrl+O` / `⌘O`. Press `Space` to preview the focused image in memory and `Esc` to return.
- **Selective extraction:** Check the files or folders you want to extract. Moving focus to preview an image does not alter your checked set. **When nothing is checked, clicking Extract restores the entire archive** to a new folder.
- **Create:** Press `Ctrl+N` / `⌘N` to pack a `.gsa` archive, or `Ctrl+E` (Windows) / `⇧⌘N` (macOS) to batch-encode individual `.gsc` files. Keep the default original mode when you need byte-exact file recovery.
- **Verify:** Click **校验** (`F5` on Windows / `⌘K` on macOS) to verify full payload integrity.

## Legacy Compatibility (`SHC` & `SHPACK1`)

Mica 2.0.0 retains read compatibility with first-generation `.shc` pixel streams and `.shpack` (`SHPACK1`) archives directly through `mica`:

~~~sh
mica inspect drawing.shc
mica unpack drawing.shc drawing.png
mica list legacy.shpack
mica verify legacy.shpack
mica unpack legacy.shpack restored-dir
~~~

Standalone CLI and Windows packages also bundle the first-generation `shc` and `shpack` binaries (plus `Mica Studio.exe`, `Mica Archive.exe`, and the CPU-only [C SHC decoder SDK](src/decoder/shc.h) on Windows) for existing scripts and cross-image `.shpack` workflows. Detailed first-generation codec tables (26 modes, Direct3D 11 / Metal neural fitting, and `shpack optimize --cross-image`) are documented in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/WINDOWS.md](docs/WINDOWS.md), and [benchmark/summary.md](benchmark/summary.md).

## Documentation & Development

- **Formats & internals:** [Architecture](docs/ARCHITECTURE.md) · [GSA1 Archive Specification](docs/GSA1.md) · [GSC1 Source Records](docs/GSC1-SOURCE.md) · [MPR1 PNG DEFLATE Replay](docs/MPR1.md) · [GSM1 PNG Metadata](docs/GSC1-METADATA.md)
- **APIs & platforms:** [CLI Reference](docs/MICA-CLI.md) · [C++ Viewer API](docs/MICA-VIEWER.md) · [Single-Image C++ API](docs/MICA-IMAGE-API.md) · [macOS Metal](docs/METAL.md) · [Windows & CUDA](docs/CUDA.md) · [Linux](docs/LINUX.md)
- **Quality & benchmarks:** [Build & Test](docs/BUILD.md) · [Cross-Platform Validation](docs/CROSS_PLATFORM_VALIDATION.md) · [Verification Corpus](docs/MICA-CORPUS.md) · [Benchmark Protocol](docs/BENCHMARK.md) · [Benchmark Reports](benchmark/README.md)
- **Project governance:** [Contributing](CONTRIBUTING.md) · [Release Process](docs/RELEASING.md) · [Changelog](CHANGELOG.md) · [Security Policy](SECURITY.md) · [Code of Conduct](CODE_OF_CONDUCT.md)

## License & Notices

Mica's source code and documentation are licensed under the [MIT License](LICENSE). Development included AI assistance from OpenAI Codex. Third-party library licenses, embedded legacy model weights, and research references are documented in [THIRD-PARTY.md](THIRD-PARTY.md) and [docs/PROVENANCE.md](docs/PROVENANCE.md).

This software is based in part on the work of the Independent JPEG Group.
