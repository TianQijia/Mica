# Mixed second-generation GSA · CUDA and Metal · 2027-01-01

[Benchmark index](../) · [Reproduction script](../../scripts/benchmark-mixed-gpu.py) · [Format notes](../../docs/GSA1.md) · [Source reconstruction](../../docs/GSC1-SOURCE.md) · [Integration PR #25](https://github.com/TianQijia/Mica/pull/25)

## Scope and input

Runtime revision: `5f49ce90bc6b57ccf140d192d6027e63de0b69be`. Native Windows x64 RTX 5060 CUDA and Apple M4 macOS arm64 Metal, four jobs and a 1,024 MiB tracked device-buffer budget. Each machine independently generated the same fixture using the official QOI tar and deterministic generator. This is **not** the full 2,843-image QOI benchmark and is not a standalone codec-kernel microbenchmark.

- 55 original files, 46,922,087 bytes.
- Manifest SHA-256: `80d121725b7a41b7318a5caaa21a0411a4bbbd3d9ae6eba6e5621061577087cf` (sorted relative path, byte count and original file SHA-256, tab-separated).
- 16 QOI source PNGs, 16 derived uncompressed classic TIFFs (including both endian orders and physically shuffled strips), 16 derived BI_RGB BMPs (orientation and padding exercised), two synthetic text/CSV documents, and five JPEG/AVIF/WebP/GIF/ZIP fixtures.
- All 55 paths, lengths and original file SHA-256 values matched after unpacking in every run. Packing also independently verifies the written archive.

## Native results

Three runs per profile, six per device; median elapsed wall-clock seconds with process startup, disk I/O, device transfers, synchronization, and in-command integrity checks. The separate verify column is a separate full archive verification command. No cache flushing or controlled background-load experiment was performed.

| Device | Profile | Archive bytes | Pack (s) | Verify (s) | Unpack (s) |
|---|---|---:|---:|---:|---:|
| RTX 5060 CUDA | Default | 14,607,504 | 0.373290 | 0.217183 | 0.248097 |
| RTX 5060 CUDA | Fast | 15,443,437 | 0.316263 | 0.184291 | 0.218660 |
| Apple M4 Metal | Default | 14,704,539 | 0.305015 | 0.115891 | 0.118526 |
| Apple M4 Metal | Fast | 15,635,705 | 0.226741 | 0.091404 | 0.096456 |

Default reduced this particular mixed fixture by 68.87% on CUDA and 68.66% on Metal. Both devices selected native recipes for all 16 BMPs and 16 TIFFs in both profiles. Each run had two CPU-ZSTD document entries and all five precompressed media/ZIP fixtures as CPU-STORE; PNG candidate decisions also account for additional store entries and differ across profile/backend. These are exact-original archive sizes, not pixel-only compression. The systems' different CPU, memory and storage also contribute to the elapsed results; the table alone does not isolate GPU speed or establish an acceleration factor against an older CPU writer.

| Device | Profile | Pack GPU buffers (B) | Verify/unpack GPU buffers (B) | Pack host RSS (B) |
|---|---|---:|---:|---:|
| RTX 5060 CUDA | Default | 321,716,224 | 205,062,144 | 163,536,896 (median) |
| RTX 5060 CUDA | Fast | 249,102,336 | 116,064,256 | 165,224,448 (median) |
| Apple M4 Metal | Default | 262,930,432 | 118,358,016 | 84,639,744 (maximum) |
| Apple M4 Metal | Fast | 153,747,456 | 71,827,456 | 73,744,384 (maximum) |

Tracked GPU buffers are not complete device memory usage; host process RSS is a distinct measurement. The two values must not be added to infer total unified memory on Apple Silicon. The RSS summaries use different statistics, as marked.

## Routing and verification

- CPU workers perform independent ordinary Zstd/STORE, optional CPU JPEG entropy replay, preparation and original SHA-256 work; one GPU owner handles GPU-native PNG/BMP/TIFF work and an ordered writer preserves archive layout. Device creation is lazy: ordinary-file and selective CPU-only archive tests measured **0/0** device buffers on both machines.
- Mixed pack counters showed two CPU jobs and 33 device jobs on both devices, with pending CPU work observed during device submissions and preparation/writer overlap. Counters indicate scheduler overlap, not a measured concurrent kernel timeline or proof of constant contention-free operation.
- Compatible PNG exact reconstruction, BI_RGB 24/32-bit BMP, and classic single-IFD uncompressed 8-bit strip TIFF use specialized native paths where profitable and within budget. TIFF tiled, compressed, planar, multipage, 16-bit and BigTIFF are not established GPU recipe cases. Unprofitable or unsupported inputs fall back without discarding original metadata. GSA stores recognized already-compressed media as CPU originals; ordinary documents can use CPU Zstd. GSC can also retain opaque image originals. Native GPU JPEG reconstruction is **not** implemented; JER1 is CPU-only.
- Both platforms passed seven native suites on the stated revision: TIFF (CPU ordinary fallback expectations), CPU ordinary, CPU mixed documents, archive publication/invalid input/sparse 4 GiB selection, common image sources including JPEG, PNG/BMP mixed and corruption, and fast historical-reader/determinism. These checks cover lossless source reconstruction, fallback labels, corruption rollback, selective extraction and historical second-generation reader compatibility. The full native Archive CLI build on Mac linked the unchanged first-generation decoder static library. This is not an exhaustive revalidation of every first-generation format/version, nor a GUI test.
- Additional TIFF16 tests at the same 1 GiB device budget: CUDA 28,852,330 input B → 9,280,660 archive B; Metal 28,852,318 input B → 9,280,648 archive B. Each selected 12 native TIFFs and four CPU-STORE entries, with all original hashes exact. The 12-byte source-size difference is from Pillow version; unlike the main benchmark these fixtures are not a byte-identical cross-device timing basis. Independent TIFF admission now includes the formerly excluded eligible 18 MiB TIFF.

## Reproduce

Build the native GPU Archive CLI from the runtime revision above using the platform [build instructions](../../docs/BUILD.md). Install Python and Pillow; supply the local official QOI archive containing the 2,843 eligible PNGs. The corpus directory must not already exist. Run on each backend with its native `shpack` executable:

```sh
python scripts/benchmark-mixed-gpu.py QOI.tar mixed-input --shpack PATH_TO_NATIVE_SHPACK --jobs 4 --budget-mib 1024 --count 16 --runs 3 --expect-manifest 80d121725b7a41b7318a5caaa21a0411a4bbbd3d9ae6eba6e5621061577087cf --out mixed-results.json
```

The script selects Metal/CUDA for the current OS, applies the memory budget, records each run, emits the median, checks routing of media/documents and validates all output bytes. For a second run over an existing generated corpus, append `--reuse`; the script verifies the saved manifest. Keep the original corpus and large per-run logs outside Git.
