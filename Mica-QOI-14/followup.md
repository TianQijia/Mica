## Desktop concurrency and memory follow-up · aae6dc7

Archive now passes the selected task count to the bundled shpack executable for pack, optimize, verify and extraction. Auto uses half the logical processors rounded down, clamped to 1–6. Explicit jobs range from 1 to 8. The new independent CPU option for Balanced packing disables cross-image references and GPU training. Single-image Studio/shc retain their existing codec path. In-flight operations keep their existing close guard, progress and error handling. No new in-flight cancellation protocol.

### Windows x64 · full QOI archive suite

Windows 11 x64, Core Ultra 7 265, 20 logical processors, 32 GiB, Balanced power plan, LLVM-MinGW Clang 23.1.8 Release (-O3 -DNDEBUG), same static dependencies. CPU only. No affinity changes, no cache flush, no dedicated idle host. Single observations except where explicitly repeated. Results include process startup and I/O. Compare as engineering measurements, especially for adaptive choices.

Official tar 1,147,070,464 B, SHA-256 `00166f555ca760e23647025e46d9b046e03cd2e22869d4ecb496edc527cd0d7d`. The official stage selected 2,843 PNGs across 13 groups, 1,128,850,607 B and 1,278,278,638 pixels. Manifest SHA-256 `019c85dbd28af8dbb8294b0c001ce4f79ea67b94c0a20f2829a213355cf1254b`.

The external harness called stage, measure and check_tree in scripts/benchmark-archive.py. Each complete row passed CLI verify, info size/index checks and exact restored paths, lengths and file SHA-256 for all 2,843 files. Verification is outside wall times. Pack uses --cpu --jobs 5, plus --independent --codec speed for SPD1, --independent for independent Balanced, or --fast for Fast. Unpack and verify use --jobs 5. No Max benchmark.

| Mode | Commit | Pack s | Unpack s | Peak working set B pack / unpack | Peak private commit B pack / unpack | Archive B | Saved | Pre-run host CPU |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Balanced | 3027b8e | 229.189 | 113.504 | 816467968 / 491597824 | — | 909865702 | 19.39893% | 11.9% |
| Balanced | dcb133c | 142.592 | 87.128 | 1128464384 / 444817408 | — | 908813022 | 19.49218% | 11.5% |
| Balanced | 2fc8451 | 210.930 | 83.793 | 504041472 / 426823680 | 515657728 / 421421056 | 899129172 | 20.35003% | 11.0% |
| Balanced | aae6dc7 | 176.166 | 83.897 | 488534016 / 426577920 | 488017920 / 421023744 | 899129172 | 20.35003% | 10.3% |
| Independent SPD1 | 3027b8e | 176.115 | 108.187 | 794382336 / 470167552 | — | 901881681 | 20.10620% | 10.4% |
| Independent SPD1 | dcb133c | 129.168 | 79.093 | 741937152 / 328323072 | — | 901881681 | 20.10620% | 14.2% |
| Independent SPD1 | 2fc8451 | 157.649 | 71.682 | 221421568 / 285904896 | 221499392 / 280420352 | 901881681 | 20.10620% | 11.1% |
| Independent SPD1 | aae6dc7 | 143.880 | 73.158 | 368775168 / 289976320 | 369594368 / 284573696 | 901881681 | 20.10620% | 9.7% |
| Independent Balanced | 3027b8e | 179.724 | 108.962 | 809361408 / 471617536 | — | 906719139 | 19.67767% | 13.0% |
| Independent Balanced | dcb133c | 131.354 | 75.768 | 752836608 / 296759296 | — | 904550043 | 19.86982% | 9.4% |
| Fast | 3027b8e | 4.601 | 3.408 | 20484096 / 14934016 | — | 1121591383 | 0.64306% | 12.8% |
| Fast | dcb133c | 4.474 | 1.510 | 25165824 / 20992000 | — | 1121591383 | 0.64306% | 14.3% |
| Fast repeat | 3027b8e | 4.532 | 36.715 | 20086784 / 15568896 | — | 1121591383 | 0.64306% | 13.9% |
| Fast repeat | dcb133c | 3.005 | 1.359 | 24584192 / 20770816 | — | 1121591383 | 0.64306% | 11.1% |

Compared with 3027b8e, aae6dc7 reduced Balanced pack wall time by 23.1% and peak working set by 40.2%. Compared with dcb133c, the pack peak fell by 56.7% while wall time increased by 23.5%. Balanced calibrates codecs by timing sample round trips. The two follow-up builds produced the same Balanced bytes. Both differ from 3027b8e and dcb133c. Do not attribute their unpack differences solely to decoder performance. The Fast repeat reversed order and the old reader had an unexplained 36.715 s outlier with only seven thread samples. Avoid deriving a speedup from that observation. Dashes indicate an unrecorded counter. Peak private commit uses PeakPagefileUsage.

**Same archive control** · Both readers unpacked the 3027b8e Balanced archive with jobs 5 and passed all 2,843 file checks. 3027b8e used 109.106 s wall, 394.172 s CPU, 3.613 cores on average and 494096384 B peak working set. dcb133c used 89.784 s wall, 414.797 s CPU, 4.620 cores and 441335808 B peak. This control predates the follow-up.

### Read-ahead diagnosis

Instrumented pack-only probes on dcb133c, same five workers. The only controlled change was the outstanding window. Both runs used identical counters. The last four columns describe the sample with the highest combined retained bytes at ordered dequeue, including the head. Completed buffers are measured by vector capacity, dependency cache by logical bytes. Samples exclude live codec scratch and do not necessarily coincide with the OS peak.

| Slots | Pack s | Peak working set B | Peak commit B | Source B | RGB + alpha B | Zstd candidate B | Cache B |
|---:|---:|---:|---:|---:|---:|---:|---:|
|10|144.596|1122762752|1126862848|26582363|186564537|8659719|264725691|
|5|188.674|812642304|821403648|28643506|75937395|4506587|264623673|

The adaptive runs produced different streams. Queue retention contributes to pressure but does not account for every byte of the peak. The first 32/96 MiB limits in 2fc8451 reduced memory but slowed packing. The follow-up keeps the worker count and the deep window for small inputs. It charges four bytes per pixel and twice the source length against an additional queue estimate capped at 96 MiB with cross-image search or 192 MiB without, and at one eighth of the OS budget. A single large input may advance alone. These estimates are separate from the pre-existing scratch and cache checks. The process working set can exceed them.

### Independent SPD1 task scaling

Average cores = process user + kernel seconds divided by wall seconds. Codec threads can add concurrency within a task. All rows below produced the same 901881681 B archive as 3027b8e, SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`.

| Commit | Jobs | Pack / unpack s | CPU s | Average cores | Peak working set B |
|---|---:|---:|---:|---:|---:|
|dcb133c|1|506.745 / 354.895|628.203 / 398.703|1.240 / 1.123|193191936 / 344014848|
|dcb133c|2|264.260 / 174.235|631.250 / 391.891|2.389 / 2.249|317550592 / 146194432|
|dcb133c|4|150.691 / 88.138|631.422 / 389.047|4.190 / 4.414|604770304 / 279265280|
|dcb133c|5|128.187 / 75.863|639.484 / 414.953|4.989 / 5.470|738222080 / 285233152|
|aae6dc7|4|161.823 / 87.591|627.438 / 385.000|3.877 / 4.395|318271488 / 286052352|
|aae6dc7|5|143.880 / 73.158|644.016 / 400.547|4.476 / 5.475|368775168 / 289976320|

At jobs 5, fixed SPD1 used 50.3% less peak packing memory than the dcb133c A/B run, with 11.4% longer pack time. From four to five tasks on aae6dc7, pack time fell 11.1% (161.823 to 143.880 seconds). The queue bound makes large-image overlap more conservative. This remains a throughput trade-off. Jobs 1 and 2 were measured on dcb133c only.

<details><summary>Archive SHA-256 and entry counts</summary>

**Balanced · 3027b8e**
- SHA-256 `8f024a34a5f4ee69f56ba319417553a1edc1eefeb678ca63a91c9e238bfe5b15`
- Codec counts `{'DIC1': 182, 'FUS1': 44, 'TUR1': 612, 'SPD1': 382}`
- Storage kinds `{'zstd': 247, 'store': 1271, 'SHC-RGBA': 475, 'layers': 49, 'tiles': 54, 'SHC-FUS1': 44, 'alias': 2, 'SHC-TUR1': 610, 'SHC-SPD1': 91}`

**Balanced · dcb133c**
- SHA-256 `a30b2b56a65f27163b7103d600159a98dbb4ac99a003b487a8f6ec5aa82ce859`
- Codec counts `{'DIC1': 182, 'TUR1': 629, 'FUS1': 19, 'SPD1': 391}`
- Storage kinds `{'zstd': 246, 'store': 1271, 'SHC-RGBA': 475, 'layers': 49, 'tiles': 54, 'SHC-TUR1': 627, 'alias': 2, 'SHC-FUS1': 19, 'SHC-SPD1': 100}`

**Balanced · 2fc8451**
- SHA-256 `88788ef61672652e6e11c8744080ad991bc530c213d90910465b7cde4b115e86`
- Codec counts `{'DIC1': 182, 'TUR1': 25, 'SPD1': 1020, 'FUS1': 1}`
- Storage kinds `{'zstd': 247, 'store': 1270, 'SHC-RGBA': 476, 'layers': 47, 'tiles': 49, 'SHC-TUR1': 25, 'alias': 2, 'SHC-SPD1': 726, 'SHC-FUS1': 1}`

**Balanced · aae6dc7**
- SHA-256 `88788ef61672652e6e11c8744080ad991bc530c213d90910465b7cde4b115e86`
- Codec counts `{'DIC1': 182, 'TUR1': 25, 'SPD1': 1020, 'FUS1': 1}`
- Storage kinds `{'zstd': 247, 'store': 1270, 'SHC-RGBA': 476, 'layers': 47, 'tiles': 49, 'SHC-TUR1': 25, 'alias': 2, 'SHC-SPD1': 726, 'SHC-FUS1': 1}`

**Independent SPD1 · 3027b8e**
- SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- Codec counts `{'SPD1': 1314}`
- Storage kinds `{'zstd': 255, 'store': 1272, 'SHC-RGBA': 537, 'SHC-SPD1': 777, 'alias': 2}`

**Independent SPD1 · dcb133c**
- SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- Codec counts `{'SPD1': 1314}`
- Storage kinds `{'zstd': 255, 'store': 1272, 'SHC-RGBA': 537, 'SHC-SPD1': 777, 'alias': 2}`

**Independent SPD1 · 2fc8451**
- SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- Codec counts `{'SPD1': 1314}`
- Storage kinds `{'zstd': 255, 'store': 1272, 'SHC-RGBA': 537, 'SHC-SPD1': 777, 'alias': 2}`

**Independent SPD1 · aae6dc7**
- SHA-256 `38f20113a8f01158eaf2383fc6ef3d0acdf4218b2d0dce7ee14344a3ded156d3`
- Codec counts `{'SPD1': 1314}`
- Storage kinds `{'zstd': 255, 'store': 1272, 'SHC-RGBA': 537, 'SHC-SPD1': 777, 'alias': 2}`

**Independent Balanced · 3027b8e**
- SHA-256 `1187306a80e88bd02b34035824c3b15c52d9aa24522623997cc23db5a586dd13`
- Codec counts `{'DIC1': 856, 'TUR1': 117, 'SPD1': 342, 'FUS1': 1}`
- Storage kinds `{'zstd': 253, 'store': 1272, 'SHC-RGBA': 537, 'SHC-TUR1': 117, 'alias': 2, 'SHC-DIC1': 652, 'SHC-FUS1': 1, 'SHC-SPD1': 9}`

**Independent Balanced · dcb133c**
- SHA-256 `b2f1e50e030f78103fe3d28ad2b5e3f5e3df30a3db422c07d888f19ee3b3b43a`
- Codec counts `{'DIC1': 882, 'TUR1': 292, 'FUS1': 2, 'SPD1': 140}`
- Storage kinds `{'zstd': 253, 'store': 1272, 'SHC-RGBA': 537, 'SHC-DIC1': 678, 'alias': 2, 'SHC-SPD1': 101}`

**Fast · 3027b8e**
- SHA-256 `8561698b9a2d901750ac897f414f2585917b3871dd9b71c98186199c4adbeb00`
- Codec counts `{}`
- Storage kinds `{'store': 2537, 'zstd': 304, 'alias': 2}`

**Fast · dcb133c**
- SHA-256 `8561698b9a2d901750ac897f414f2585917b3871dd9b71c98186199c4adbeb00`
- Codec counts `{}`
- Storage kinds `{'store': 2537, 'zstd': 304, 'alias': 2}`

**Fast repeat · 3027b8e**
- SHA-256 `8561698b9a2d901750ac897f414f2585917b3871dd9b71c98186199c4adbeb00`
- Codec counts `{}`
- Storage kinds `{'store': 2537, 'zstd': 304, 'alias': 2}`

**Fast repeat · dcb133c**
- SHA-256 `8561698b9a2d901750ac897f414f2585917b3871dd9b71c98186199c4adbeb00`
- Codec counts `{}`
- Storage kinds `{'store': 2537, 'zstd': 304, 'alias': 2}`

</details>

[Native CI at aae6dc7](https://github.com/TianQijia/Mica/actions/runs/52940186439) passed Windows x86/x64 and macOS arm64. The optional hosted QOI jobs were skipped. Local Windows x64 CTest covered archive edges, low memory, copy/alias, corruption, fixed neural lanes, Studio and Archive. The isolated desktop test caught a compact layout overlap. It passed on rerun after correcting the layout. The final queue adjustment passed both the Windows GUI and archive edge tests again. The AMD-specific case was skipped locally. No local macOS GUI result is claimed.