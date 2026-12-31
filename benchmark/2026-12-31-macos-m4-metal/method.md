# Reproducing the Apple M4 run

[Results](README.md) · [中文](README.zh-CN.md) · [CLI and build](../../docs/METAL.md) · [Windows measurements](../2026-12-31-windows-x64-cuda/)

## Inputs and build

| Item | Value |
|---|---|
| Timed code | [6efe144](https://github.com/TianQijia/Mica/tree/6efe144640dfa414ee8695decb34fa6f7002d450) from [PR 15](https://github.com/TianQijia/Mica/pull/15) at `a52260e` |
| Host | Apple M4, Mac16,10, arm64, 10 CPU cores, 32 GiB unified memory, macOS 26.5.2 (25F84) |
| Build and measurement | Apple clang 17.0.0 (1700.6.3.2), macOS SDK 26.2, Python 3.13.3, Pillow 11.3.0 |
| QOI Benchmark Suite | 2,843 PNGs from 13 groups, 1,278,278,638 pixels, 1,128,850,607 bytes |
| Original tar SHA-256 | `00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d` |
| Eligible file manifest SHA-256 | `019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b` |
| `mica-bench` SHA-256 | `df01e345bb505a208c82d992c0971358ee7dd89f02f2f1642ee624ebb0518952` |
| `shc` SHA-256 | `1dd7a159d025191b0ff36b6a0a22f58337d3e1f0045662104bbd1160f43a3666` |
| `shpack` SHA-256 | `a80a930ad84d4a396acff02a6f571ed286eab6ce675b7ada82075a1cc90c6656` |

The M4 measurements above precede the [shared wavefront refactor](https://github.com/TianQijia/Mica/commit/d184f8802370eb2228eb90e720b0bbf294bae218). That change moves region traversal, histogram normalization and predictive rANS into device headers shared by CUDA and Metal. It keeps the measured preset thresholds and wire layout. The timings belong to the executables identified here.

The [project filter](../../scripts/benchmark_qoi.py) excluded five files from the 2,848 PNGs. Two had invalid endings (`anime_girl_PNG22.png` and `dreamcatcher_PNG28.png`), one had an invalid PNG or checksum (`Htdamg_affinity.png`), one used 16-bit samples (`viber_PNG2.png`) and one exceeded the common WebP dimensions (`phoboslab.org.png`). The original tar stayed unchanged. The benchmarks use a separate build directory and leave the large inputs and per-trial logs outside version control.

## Commands

Use the project [build prerequisites](../../docs/BUILD.md) and the [existing tar](../../docs/BENCHMARK.md) under `build/benchmarks/`. Run these commands from the repository root, using fresh output paths. The GPU and CPU benchmark processes ran separately. File caches remained enabled.

```sh
make build
make benchmark-tools
make test
make test-large
make test-metal
./scripts/macos/test-metal.sh --large

MICA_GPU=metal python3 -B scripts/benchmark-images.py --all --warmup --runs 3 \
  --modes speed turbo gsc1 gsc1-fast --csv full.csv --json full.json
MICA_GPU=metal python3 -B scripts/benchmark-images.py --all --warmup --runs 3 \
  --modes gsc1 gsc1-fast --csv sustained.csv --json sustained.json
MICA_GPU=metal python3 -B scripts/benchmark_qoi.py --per-group 1 \
  --modes speed gsc1 gsc1-fast --csv startup.csv
MICA_GPU=metal python3 -B scripts/benchmark-archive.py --all --jobs 5 \
  --modes metal metal-fast --runs 3 --json metal.json
MICA_GPU=cpu python3 -B scripts/benchmark-archive.py --all --cpu --jobs 5 \
  --modes fast balanced --runs 1 --json cpu.json
```

## Timing and verification

- [In memory](images.csv) uses one worker. For each image the worker rotates mode order, warms up once and takes three measurements per mode. Encode and decode times are separate medians per image, averaged with equal weight. P95 uses rank `ceil(0.95 × N)`. Frame creation, transfer or shared-memory access, both frame checksums and completion waits are timed. Context setup, PNG loading, histograms and final byte comparisons are outside the timers. Opaque pixels use RGB, otherwise straight RGBA. The CLI has a separate PNG round-trip test that checks the original channel count.
- [Groups](groups.csv) and [frame modes](routes.csv) use the same medians. The `rotating` rows have both CPU and both GPU modes. The `sustained` rows omit the CPU modes and retain PNG preparation and validation between images. Only the rotating schedule supplies same-machine speedups against SPD1 and TUR1.
- [Separate processes](cold-start.csv) use the first eligible file by path in each group, one measurement per operation. The clock includes process startup, PNG conversion, file I/O and publication. A separate `verify` and independent straight RGBA comparison follow. The input manifest SHA-256 is `765c1241c962b7288cf9d472d2c95e05a117e02a04ab4a2f90c9eca40f093b1d`. The OS may cache shader compilation. Peak RSS comes from Darwin `wait4`. Windows reports peak working set separately.
- [Archives](archive.csv) use independent processes and five jobs. Pack includes reopening and verifying the new archive. Unpack includes reconstruction, file hashing and writing the output tree. A further `verify`, index check and independent path, length and SHA-256 comparison run outside the timers. Each GPU mode ran three times with alternating order. The two CPU reference modes ran once each on the same Mac and build. GPU figures are means. Rows list each trial, peak RSS in bytes and member counts. Stored originals count toward size and time and perform no GPU compression.
- The size criterion follows the Windows report. Output may grow by at most 3% and savings against the input PNGs may drop by at most two percentage points. Speedup divides the CPU time by the Metal time. A hardware time ratio divides the Mac time by the Windows time. Different CPUs, drivers, OS versions and builds limit hardware comparisons.

## Matching the Windows archive policy

The [control run](windows-policy.csv) used a temporary copy of [gpb1.cpp](../../src/engine/gpu/common/formats/gpb1.cpp) in which only `policy()` selected the CUDA branch for both builds. The kernels and driver remained Metal. To reproduce it in a disposable source tree, keep the `#else` body in that function and remove the conditional plus the Metal-specific body. Rebuild `shpack` and run the same Metal archive command with a new JSON path. The control executable's SHA-256 was `286d160d5ac9362c2730c8a3e30e21638015639993ed5c73c72804b3577929d9`. This experiment adds no product preset.

The Windows comparison uses the [published timing rows](../2026-12-31-windows-x64-cuda/) from revision `9093014`. [Interchange tests](../../tests/cuda/INTEROP.md) used RTX 5060 packets from `a52260e`. These are different measurements. A hardware run of the refactored CUDA build remains outstanding.

## Queue diagnostic

[queues.cpp](queues.cpp) uses the same public GSC1 codec. [queue-input.py](queue-input.py) passes the first 12 eligible images per group, 156 images and 164,812,003 pixels, using the same RGB/RGBA conversion as the project worker. The input manifest SHA-256 is `c6d8727ef67e0c15199c1fc6fe3bf6bda4e9e438fcd94c73b13c38b0dd20a80b`.

The worker preloads the sample, sorts by decreasing raster size, and compares one, two and four independent Metal queues. Each worker thread has its own context. Each pass encodes all inputs, decodes all outputs and then checks every pixel byte. Timing includes task launch, materializing outputs and synchronization. It excludes setup, PNG reads and the final comparison. The order of queue counts rotates over six measured passes after one warm-up. [Raw times](queues.csv) are milliseconds per 156-image batch. The medians measure throughput across independent images. A single image keeps the original CLI execution path.

Run in Bash at the repository root.

```bash
set -euo pipefail
run=benchmark/2026-12-31-macos-m4-metal
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
source scripts/macos/gsc-metal.sh
embed_gsc_metal "$work"
clang++ -std=c++17 -O3 -ffp-contract=off -fobjc-arc -DNDEBUG -DMICA_METAL \
  -iquote . -I"$work" "${gsc_core[@]}" "$run/queues.cpp" \
  -framework Foundation -framework Metal -o "$work/queues"
PYTHONPATH=scripts python3 -B "$run/queue-input.py" | \
  MICA_GPU=metal "$work/queues" > queues-local.csv
```

## Reading the diagnostic data

[Paired results](comparison.csv) compare the M4 and RTX 5060. For GSC1, `rotating` gives milliseconds per image and `startup` gives the 13-image total in seconds. For GSA1, `tuned` uses the two published presets and `matched` uses the Windows policy on both devices. Both are seconds per full archive. The byte delta is relative to Windows. The combined ratio divides the sum of the two Mac times by the corresponding Windows sum.

[Activity](activity.csv) samples the whole-device `Device Utilization %` counter in IOAccelerator performance statistics about twice a second, including desktop activity. Sampling began partway through the rotating run at progress marker 1,251. The `observed` row for that run therefore covers only its tail. The matched window covers the five progress markers from 1,276 through 1,376, each marking a 25-image block. The sustained, archive, matched control and CPU-only rows cover the corresponding processes, including setup and validation. Sampling counts depend on elapsed time.

[Spacing](spacing.csv) uses the first eligible `icon_512`, `photo_kodak` and `textures_pk` samples in [the CLI input list](cold-start.csv). The test retains one context and the same raster. It times an encode immediately followed by a decode. Every packet and raster must match the reference bytes. For each requested pre-encode delay of 0, 2, 10 or 40 ms, it discards eight warm-ups and records eight trials, rotating order over four rounds. Each row gives the median of 32 observations. The report averages these three image medians. The `after40-N` rows instead give the median of 12 bursts at position N after one 40 ms pause per burst.

The measured gap runs from the previous decode return to the start of the next encode and includes the pixel comparison. The timed operations exclude this gap. A temporary instrumented driver added `GPUEndTime - GPUStartTime` after each Metal command buffer finished. GPU columns report those sums in milliseconds. This device exposes timestamps, so the experiment cannot isolate frequency changes from other scheduling or memory effects.
