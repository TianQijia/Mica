# Mica SPD2 cross-platform benchmark / 第二代引擎实测

These results use the same selected 13 original PNGs (13,280,833 bytes), not the full QOI corpus. Some Windows/WSL mixed-archive trials additionally use the separate documented 55-file corpus. Measured inputs, binary SHA-256, flags, host/device memory accounting and raw trials are linked below. The legacy SPD1 speed entry uses its existing thread strategy; it is not a single-thread SPD1 reference. Do not compare hot in-process results with CLI disk-to-disk numbers or compare different hardware as if normalized.

## Matched 13-image hot pixel core, default (milliseconds)

| Native hardware, stock C | Legacy SPD1 encode/decode | SPD2 CPU1 encode/decode | SPD2 CPU4 encode/decode | SPD2 GPU encode/decode |
|---|---:|---:|---:|---:|
| Apple M4, macOS | 270 / 216.5 | 835.4 / 882.9 | 238.6 / 234.2 | Metal 29.6 / 29.3 |
| Core Ultra 7 265, Windows / RTX 5060 | 427.717 / 214.987 | 1281.994 / 1686.227 | 383.315 / 423.000 | CUDA 15.301 / 14.959 |
| Same host, Ubuntu 24.04 WSL2 / RTX 5060 | 432.527 / 220.097 | 1181.274 / 1032.090 | 348.644 / 268.797 | CUDA 16.695 / 15.018 |

## Exact GSA1 default, 13-image disk-to-disk (seconds)

| Hardware, stock C | CPU1 pack/unpack | CPU4 pack/unpack | GPU pack/unpack |
|---|---:|---:|---:|
| Apple M4, macOS | 3.316 / 1.525 | 1.988 / .889 | Metal .354 / .137 |
| Windows / RTX 5060 | 4.487 / 2.358 | 2.189 / 1.038 | CUDA .387 / .218 |
| Ubuntu 24.04 WSL2 / RTX 5060 | 3.671 / 1.665 | 2.025 / .891 | CUDA .471 / .294 |
| Debian 13 Xeon cloud (C + path fixes) | 8.985 / 3.962 | 6.109 / 2.938 | no GPU |

CPU multiple-worker throughput improves over the SPD2 one-worker path, but SPD2 CPU memory and original-file compression ratio are not always better than SPD1. GPU core throughput is much faster, but the ratio changes by source encoding and the speed benefit shrinks for complete CLI file I/O. Compare verify time, archive bytes and RSS separately in each detailed report; device allocation limits are not overall process or driver memory. F1 strictly enforces the total CPU worker cap, and F2 improves the partition on the measured Mac sample; stock C's faster oversubscribed time is deliberately not presented as final.

## Native evidence and detailed reproducibility

- [Apple M4 stock C](macos-m4/README.md), [tables](macos-m4/tables.md), [raw summaries](macos-m4/summary.json).
- [Windows and Ubuntu WSL2 stock C](windows-wsl-c/README.md), [all performance tables](windows-wsl-c/PERFORMANCE.md), [aggregate CSV](windows-wsl-c/bench.csv) and raw per-image/CLI trials (including fast, RSS, source sizes, device peak and hashes).
- [Debian cloud SPD1/CPU comparison](LINUX-CPU.md) on C + local path/rollback fixes.
- [Integrated F1 exact native Mac verification](interop/mac-third-exact-9a5632b/README.md) and [Debian no-driver build/package evidence](linux-debian13-F/README.md), including the Linux native CPU and compiled CUDA capability/ABI checks.
- [Mac F1 strict budget cost](macos-m4-fallback-budget/README.md), [F2 worker split alternating A/B](macos-m4-worker-split/README.md) and [Debian F1/F2 sample](linux-debian13-worker-split/README.md).
- [Actual 7×7 baseline interoperability matrix and build/run commands](../../docs/CROSS_PLATFORM_VALIDATION.md). The first six readers are stock C and the independent Debian reader is F1; the exact F1 Mac machine reread and historical/native device checks are separate evidence.

Linux CUDA execution was real RTX 5060 under WSL2; bare-metal Linux CUDA is not tested. GitHub hosted Ubuntu 24.04 verified the actual Linux CPU and CUDA-linked no-driver packages, not GPU kernel execution. No benchmark used a GPU mock as physical-device evidence. No full QOI run, no Linux GUI.
