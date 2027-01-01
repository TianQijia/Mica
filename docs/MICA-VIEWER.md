# Mica viewer API

Use C++17 and include `gsc_viewer.hpp` and `gsa1.hpp` from
`src/engine/gpu/common/formats`. Run synchronous calls on a worker thread.
Results own their memory. See [Mica CLI](MICA-CLI.md) for shell usage.

```cpp
using namespace mica::gsc;
ReadOptions options;
options.jobs = 4;
options.maxBytes = 64u << 20;
options.cancelled = [&generation, ticket] { return generation.load() != ticket; };
auto metadata = inspect(imagePath);
auto pixelsOrSource = preview(imagePath, options);
auto exact = readOriginal(imagePath, options);
gsa1::Selection paths{"photos/a.png", "photos/b.png", "notes/"};
auto files = gsa1::readSelected(archivePath, paths, options);
auto images = gsa1::previewSelected(archivePath, {"photos/a.png", "photos/b.png"}, options);
gsa1::restoreSelected(archivePath, newDirectory, paths, options);
```

## Checks and output

* `inspect` validates 44 or 68 GSC1 header bytes against the file size.
  IMG1 dimensions are unknown (C++ zero, JSON null). `inspectJson` emits
  version 1 with `contentVerified: false`. `gsa1::visit` checks index SHA-256,
  paths, batch directories and source headers. Copy borrowed names and
  hashes inside callbacks. Neither operation opens a codec or checks content.
* `readOriginal`, `gsa1::readFile` and `gsa1::readSelected` check SHA-256.
  A raster-only GSC1 cannot recover original bytes. GSA checks the digest
  of every touched batch.
* `preview`, `gsa1::preview` and `gsa1::previewSelected` prefer direct pixels.
  If `pixels()` is true, use width, height, stride and channels (top-down
  RGB8 or straight RGBA8). A checked raster alone leaves `originalVerified`
  false. Otherwise `data` contains the verified original. Pass image bytes
  to ImageIO or WIC with its own decoded size limit. Ordinary files return
  unchanged. Check the type before displaying. Errors propagate.
* `gsa1::restoreSelected` checks selected originals and publishes the new
  directory atomically. An empty destination verifies without writing.
  The Summary describes the whole archive. Only a full verify checks all content.

## Selection and resources

For actions on highlighted rows, set `options.expectedIndex` to the
`indexSha256` in the Summary from `gsa1::visit` and set
`options.requireSelection = true`. A changed index or an empty selection
then fails before staging. Use separate options for an explicit all action.

Use exact case-sensitive UTF-8 paths. Backslashes are normalized and trailing
separators stripped. An empty vector selects everything. Empty names,
traversal, invalid or missing paths fail before staging or decoding, even
under a selected parent. Directories include all descendants. Results are
unique in index order. Disk extraction creates required parents. Memory
reads include selected directories and empty files. Preview collections omit
directories. Single-file calls reject directories. Submit neighbouring images
together to share batches. Each touched batch runs once per call.

The 256 MiB default `maxBytes` limits the sum of returned payloads per call,
including direct pixel buffers. Zero allows only empty results. Index,
metadata, bounded batch scratch, device workspace and caller-owned buffers
are separate. Memory reads and previews create no files or staging area.
Disk and verify calls do not use this output limit.

Set `jobs` from 1 to 8 and `backend` to auto, CPU, Metal or CUDA. The
thread-safe `cancelled` callback can compare an atomic generation counter.
Cancellation throws `Cancelled` at cooperative checkpoints. A running device
operation may finish first. Recheck the ticket before displaying a result.
GSA `progress(completed, total)` is a low-level batch counter for diagnostics.
Use the structured event below to drive the UI.
Dispatch UI updates onto the UI thread. Errors throw exceptions, including
`BudgetError` for output limits.

## Progress and memory lifetime

See [image operations](MICA-IMAGE-API.md) for `packImage`, `unpackImage`
and `verifyImage`. The same `ReadOptions` applies to GSA pack, visit,
selective restore, verify and memory requests. Use the options overloads
in applications. CLI output and desktop controls subscribe to the same
`ReadOptions::onProgress(const ProgressEvent&)` callback.

| Event field | How to present it |
| --- | --- |
| `kind`, `phase`, `label`, `name` | Operation, stage, stage label and current relative path when available |
| `completed`, `total`, `unit` | Stage counters in bytes or items. A zero total is unknown. |
| `determinate`, `percent` | Display the backend percentage when determinate. Otherwise show an indeterminate control. |
| `state` | Running events followed by exactly one of `succeeded`, `failed` or `cancelled` |
| `published` | True only after committing a new file or directory. Successful verify and memory reads leave it false. |
| `cpu`, `gpu` | Concurrent per-operation snapshots. Show the active backend, stage and work counts for each lane. |
| `activityOnly` | An activity update retains the current overall progress. The six-field CLI stream omits these extra callbacks. |

Both `LaneProgress` snapshots carry `Backend backend`, `Phase phase` and
four `Wide` counters. `active` counts operations in flight. `total` counts
submissions so far. `completed` and `bytes` count successful jobs and their
input bytes. Separate stages may process the same bytes. When several
phases are active, the snapshot names one active phase. Idle lanes have
zero active jobs. The GPU backend starts as `automatic` until device work
begins. CPU and GPU jobs can overlap. Their durations include host-side
submission and synchronization and do not represent hardware utilization.
Callbacks are serialized per request and may run on worker threads.

GSA progress weights each selected file by its size with a minimum of
4096 bytes and counts split files once. Packing reserves the first 65%
for writing, followed by readback and publication. An item or phase can
finish before the operation does. `publishing` is the last cancellable
point. Only a successful terminal event has 100%. Failures also propagate
as exceptions. Never derive percentages from the item counters.

Grouped PNG encoding advances at input read, direct inflate restart
positions, pixel preparation, frame encoding and completed replay. A skipped
candidate only reports the steps it actually reached. Completed file counts
advance at the ordered archive write or after closing each staged image.
GSC batch writers may finish individual files out of input order. The
output is still published as one directory.

### Verification and diagnostics

Archive packing reopens the staged archive and verifies the index, each
stored batch and the reconstructed members before publication. Archive
reads use bounded positional I/O. A file spanning several batches keeps a
single ordered SHA-256 state. Independent complete inputs can run in
parallel using the system SHA provider or a CUDA or Metal kernel. The
device assigns one complete message to each thread. A fully resident
GPB1 group can reuse its original canvas. Small groups and long individual
messages normally use the host. Automatic verification of an ordinary-only
GSA selection avoids opening a device solely for SHA. Device errors
propagate to the operation.

`ReadOptions::digests` selects `DigestPolicy::automatic`, `cpu` or `gpu`
for eligible groups. For diagnostics the `MICA_VERIFY_BACKEND` environment
variable accepts `auto`, `cpu` and `gpu`. This controls grouped digests
independently of the codec. Index checks, split files and single-image
source digests still use the system provider. The standard frame CRC and
exact reconstruction checks remain in place.

`MICA_VERIFY_STATS=1` writes an extra diagnostic line to stderr.
`wall_us` covers the operation. `readback_us` covers a successful archive
pack from reopening the stage to the publication checkpoint. `verify_us`
measures the union of tracked verification intervals, including checks
during encoding. These intervals can overlap other work. The
`sha_gpu_batches`, `sha_gpu_messages`, `sha_gpu_bytes` and
`sha_resident_bytes` counters record completed SHA dispatches. Their C++
counterparts are `Usage::gpuDigestBatches`, `gpuDigestMessages`,
`gpuDigestBytes` and `residentDigestBytes`. `device_peak` reports the
engine's peak device allocation in bytes. `overlap_starts` counts activity
starts with work in flight on the other lane.

`MICA_MIXED_STATS=1` includes the host time servicing the codec owner
(`owner_us`, `max_owner_us`), waiting for workers or the writer and in the
ordered sink. These times can overlap. `peak_reserved_bytes` measures
the bounded packet window, separate from index memory, library workspaces
and device allocations. `MICA_PNG_STATS=1` reports the DEFLATE scan, chain,
resolve and direct-stream rounds at existing synchronization points.
Diagnostic lines are opt-in and separate from the six TSV fields.

Copy the borrowed event and dispatch to the main thread. Coalesce running
updates and always deliver the latest ticket's terminal state. Each request needs its own
`Usage` object if collecting counters. Read it after return or exception.
`peakDeviceBytes` counts engine allocations for this request, separate
from process RSS, driver allocations and the platform's image buffers.

There is no shared preview cache. Drop the last preview at selection
change, cancel, failure, document close and memory pressure. Destruction or
`Preview::release()` frees the payload. Release any native stream and
image objects that borrow its bytes first. Budget the native surface and
the original together, checking stride and height before allocation.
Discard stale results on both worker and UI threads. If a frontend caches
previews, cap total bytes and evict least recently used images on pressure,
close and idle. Keep progress callbacks independent of the window lifetime.

## Build and test

On Windows and Linux link the CMake target `mica_viewer`. Enable
`BUILD_TESTING` and run `ctest -R '^(viewer_|mica_cli_)' --output-on-failure`
in the build tree. A Linux CUDA runner also sets `MICA_TEST_CUDA=ON`.

On Apple silicon use the normal macOS prerequisites. Run the two CPU
tests below. For Metal use `MICA_VIEWER_TESTS=1 make build`, change the
binary directory to `build/bin` and replace the `cpu` backend argument
in each command with `metal`.

```sh
MICA_VIEWER_TESTS=1 make build-cpu
bin=build/cpu/bin
python3 -B tests/cross_platform/test_viewer.py "$bin/shc" "$bin/test_gsa_viewer" "$bin/test_gsc_viewer" cpu "$bin/test_viewer_lifetime"
python3 -B tests/cross_platform/mica_cli.py "$bin/mica" "$bin/shc" "$bin/shpack" --backend cpu
```

For a longer run, generate fixtures once in a new directory, then use
`test_viewer_lifetime` with the directory, backend and cycle count.
Each task logs payload, capacity after release, RSS, peak working set and
engine device bytes. The allocator can retain freed pages.

```sh
python3 -B tests/cross_platform/viewer_fixtures.py build/viewer-data --bin "$bin" --backend cpu
"$bin/test_viewer_lifetime" build/viewer-data cpu 64
```
