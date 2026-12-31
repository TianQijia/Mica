# Apple M4 · Metal CLI · 2026-12-31 UTC

[中文](README.zh-CN.md) · [Method and build](method.md) · [Windows reference](../2026-12-31-windows-x64-cuda/) · [Paired results](comparison.csv) · [Hardware interchange](../../tests/cuda/INTEROP.md) · [All runs](../)

The [timed M4 build](https://github.com/TianQijia/Mica/commit/6efe144640dfa414ee8695decb34fa6f7002d450) and [RTX 5060 measurements](../2026-12-31-windows-x64-cuda/) both predate the shared wavefront refactor.

**The M4 and RTX 5060 finished a default archive round trip in 17.48 s and 17.65 s respectively.** The M4 archive was 1.88% larger. For individual images with CPU and GPU modes interleaved, GSC1 took roughly twice as long to encode on the M4. The two workloads have different opportunities for batching.

## Straight pixels

[Totals](images.csv) · [13 groups](groups.csv) · [Frame modes](routes.csv)

The Apple M4 has 32 GiB of unified memory. One process rotated four modes over the 2,843 eligible PNGs. After one warm-up, each mode ran three times per image. We averaged the per-image medians with equal weight. All 34,116 measurements passed a byte-for-byte pixel comparison, including RGB under zero alpha. Times and ratios list encode before decode.

| Mode | Output B | Saved | M4 Encode / decode (ms) | M4 speedup |
| --- | ---: | ---: | ---: | ---: |
| CPU SPD1 | 731,621,078 | 35.19% | 10.793 / 8.565 | — |
| CPU TUR1 | 760,286,778 | 32.65% | 10.203 / 9.278 | — |
| Default | 753,055,285 | 33.29% | 1.910 / 1.714 | 5.65× / 5.00× |
| Fast | 775,466,021 | 31.30% | 1.338 / 0.984 | 7.63× / 9.43× |

Default produced 2.93% more bytes than SPD1 and saved 1.90 percentage points less. Fast produced 2.00% more than TUR1 and saved 1.34 points less. Both pass the size thresholds of 3% and two percentage points. **Neither met the corresponding 10× or 20× target in this test.**

### Interleaving and sustained work

| Mode | M4 rotating ms | RTX 5060 rotating ms | Rotating M4 / RTX time | M4 sustained ms |
| --- | ---: | ---: | ---: | ---: |
| Default | 1.910 / 1.714 | 0.968 / 0.752 | 1.97× / 2.28× | 1.068 / 1.095 |
| Fast | 1.338 / 0.984 | 0.670 / 0.458 | 2.00× / 2.15× | 0.900 / 0.707 |

Across the corpus the M4 produced 154 fewer bytes at default and 56 fewer at fast than the Windows reference. The 1,401 fitted images accounted for about 88% of default decode time. Summing all timed calls before taking medians gives 333.35 s for the two CPU modes and 53.43 s for Metal. Running only the Metal modes reduced the reported times by 28%–44%. All 17,058 measurements passed with the same output sizes. The Windows report provides only the interleaved schedule, so the effect of interleaving on CUDA remains unknown.

[Whole-device samples](activity.csv) on the same segment of game screenshots averaged 38.3% utilization with interleaving and 53.9% with the sustained schedule. The full Metal archive run averaged about 90%. These readings include desktop rendering and other activity. They cannot establish clock speed or capacity available to a single process.

In a [fixed-input test](spacing.csv), default encode and decode averaged 1.32 and 1.83 ms across three examples with no deliberate pause. With a requested 40 ms pause before each encode, the actual interval was about 44 ms and the timings rose to 2.17 and 2.34 ms. Pauses were outside the timers. Both the GPU command interval and time outside that interval increased.

### New CLI process per operation

[The 13-image sample](cold-start.csv) uses the first eligible image in each group. Each pack and unpack includes process startup, PNG handling and file I/O. A separate verification follows. The 13 inputs total 13,280,833 bytes. On the M4, GSC1 packed more slowly than SPD1 and unpacked faster in this sample.

| Mode | M4 output B | M4 Pack / unpack (s) | Windows pack / unpack (s) | M4 / Windows time |
| --- | ---: | ---: | ---: | ---: |
| CPU SPD1 | 6,353,739 | 0.6655 / 0.7841 | 1.0934 / 0.8968 | 0.61× / 0.87× |
| Default | 6,696,924 | 1.1813 / 0.5558 | 2.0569 / 1.7331 | 0.57× / 0.32× |
| Fast | 6,741,939 | 1.1598 / 0.5649 | 2.0418 / 1.7234 | 0.57× / 0.33× |

### Queue throughput

[This diagnostic](queues.csv) preloaded the first 12 eligible images per group, encoded the entire batch and decoded the entire batch. Each queue had its own context. The median of six passes includes copying completed results. The CLI and main latency comparison use one context.

| Mode | Queues | 156 images, encode / decode ms | Speedup vs one queue |
| --- | ---: | ---: | ---: |
| Default | 1 | 309.77 / 306.82 | 1.00× / 1.00× |
| Default | 2 | 212.69 / 197.81 | 1.46× / 1.55× |
| Default | 4 | 186.08 / 171.56 | 1.66× / 1.79× |
| Fast | 1 | 253.53 / 227.79 | 1.00× / 1.00× |
| Fast | 2 | 196.22 / 153.33 | 1.29× / 1.49× |
| Fast | 4 | 167.09 / 132.26 | 1.52× / 1.72× |

## Exact original files

[Trials and peak memory](archive.csv) cover the same 1,128,850,607 input bytes with five jobs. Metal times are means of three alternating trials per mode. Each CPU mode ran once. Pack includes reopening the archive and verifying it. Every trial passed independent path, length and SHA-256 checks on all 2,843 restored files.

| Mode | Archive B | Saved | M4 Pack / unpack (s) | Speedup vs CPU Balanced |
| --- | ---: | ---: | ---: | ---: |
| CPU Fast | 1,121,591,383 | 0.64% | 1.5586 / 0.4402 | — |
| CPU Balanced | 911,332,464 | 19.27% | 172.8879 / 95.4647 | — |
| GSA1 Default | 894,903,144 | 20.72% | 13.3437 / 4.1325 | 12.96× / 23.10× |
| GSA1 Fast | 931,824,384 | 17.45% | 9.1741 / 2.9417 | 18.85× / 32.45× |

CPU Fast stored 2,537 inputs directly and saved 0.64%. CPU Balanced is the comparable reference. The default Metal archive rebuilt 553 PNGs from pixels and recipes, used generic byte batches for 198 files and stored 2,092 originals. Fast used 455, 1,968 and 420 respectively. Stored files count toward total bytes and elapsed time and receive no GPU compression credit.

### Comparing archive strategies

| Selection policy | M4 Pack / unpack (s) | RTX 5060 Pack / unpack (s) | M4 / RTX time | M4 byte delta |
| --- | ---: | ---: | ---: | ---: |
| GSA1 Default · Tuned | 13.3437 / 4.1325 | 12.7042 / 4.9474 | 1.05× / 0.84× | +1.88% |
| GSA1 Default · Matched | 23.1236 / 7.5166 | 12.7042 / 4.9474 | 1.82× / 1.52× | +0.00% |
| GSA1 Fast · Tuned | 9.1741 / 2.9417 | 8.1351 / 2.9158 | 1.13× / 1.01× | +0.12% |
| GSA1 Fast · Matched | 11.4496 / 3.3940 | 8.1351 / 2.9158 | 1.41× / 1.16× | +0.00% |

The [matched control](windows-policy.csv) changed only the M4 archive policy to the thresholds and scheduling choices in the Windows build. Both presets matched the Windows archive sizes and member counts. This meant replaying 1,086 PNGs at default and 536 at fast. The Metal policy considers compression density, search cost and measured savings. It reduced default pack and unpack time by about 42% and 45% on the M4 at a cost of 1.88% more bytes. Both M4 tests used the same device batch implementation.

Both backends already batch PNG preparation and recipe replay. Within a batch Metal reads back up to 32 frame decode statuses together. The GPU performs transforms, entropy coding, frame checks and PNG reconstruction. The host handles files, paths, scheduling and separate archive SHA-256 digests. [Build identities](method.md) distinguish the Windows timings, the two-way hardware exchange and the source refactor.
