# Mica verification corpus v1

Use the same extracted case on every platform. The [reference manifest](../tests/cross_platform/corpus-v1.json)
lists ZIP and input tree SHA-256 values. Large files stay outside Git.
Benchmarks are opt-in and use Python 3.11 or newer.

| Case directory | Files | Bytes | Purpose |
| --- | ---: | ---: | --- |
| quick | 34 | 4,180,409 | Empty items, duplicates, similar images, existing ZIP and gzip files |
| early, late | 264 each | 123,585,998 each | Same paths and same originals with nine heavy inputs moved within type groups |
| large-010, large-198 | 220 each | 41,729,220 each | One padded 4609 × 2304 BMP swaps positions with a small BMP |
| mixed-4k | 73 | 71,214,570 | Stored and dynamic DEFLATE, ordinary files, large rasters, baseline and progressive JPEG |
| resident-64 | 64 | 794,880 | Small independently verifiable PNG originals in a common GPB1 batch |

Each mixed tree contains 96 BMP, 88 PNG, 32 TIFF, 16 JPEG and 32 ordinary
files, plus six directories. PNG fixtures vary all five filters, compression
levels, IDAT chunk counts and DEFLATE block counts. BMPs vary stride,
orientation and depth. TIFFs vary byte order and compression. The sixteen
small JPEGs intentionally share pixels but contain different comments.
These synthetic tests cannot predict the compression ratio of a personal
photo collection.

## Compare an archive

Verify the ZIP hash, then extract locally. Each ZIP contains a manifest
and SHA256SUMS outside the case directories. Choose one case at a time.

```sh
python3 tests/cross_platform/benchmark_corpus.py build/bin/mica Mica-v1-04-Quick/quick results/quick-cpu --case-id quick --backend cpu --jobs 1 8
python3 tests/cross_platform/benchmark_corpus.py build/bin/mica Mica-v1-01-Mixed/late results/late-metal --case-id late --backend metal --jobs 1 2 4 8 --repeat 3
```

Use the appropriate executable on Windows and `--backend cuda` for NVIDIA.
Run separately with `--gpu-mib 256` or `--gpu-mib 1024` to exercise device
limits. POSIX hosts can use `--host-mib` to lower the host allowance.
These control backend allocations. Process RSS includes additional memory.
Supply a new output directory for each configuration.

With a case ID, the runner checks the entire input before timing. It records
the executable identity, each archive index, wall clock microseconds, process
peak working set or RSS in bytes and the [native counters](MICA-VIEWER.md#verification-and-diagnostics).
It runs pack, verify and unpack in fresh processes, including startup.
The stored fraction is the archive size divided by the original size.
The largest gap measures the interval between CLI progress lines in
microseconds and includes the two percentages and the next file name.
For packing it stops at the mixed scheduler summary. It does not measure
GPU utilization. Always compare extracted contents even when compression
decisions differ.

## Generate the small and mixed cases

```sh
python3 tests/cross_platform/verification_corpus.py build/smoke --quick
python3 tests/cross_platform/verification_corpus.py build/corpus
python3 tests/cross_platform/verification_corpus.py build/images --images-only
python3 tests/cross_platform/verification_corpus.py build/corpus --order late --record my.gsa --mica build/bin/mica
```

Quick uses seed `0x4D494341`. Mixed uses deterministic per-file seeds
derived from the source ID. Use the distributed ZIPs for identical bytes
if zlib versions differ. The BMP position controls and 4K fixtures are
frozen in their own ZIPs. Tree SHA-256 covers compact UTF-8 JSON with
sorted keys, relative POSIX paths, lengths, file SHA-256 values and a
sorted list of directories. The runner ignores Finder's .DS_Store files.
