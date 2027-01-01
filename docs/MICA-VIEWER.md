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
GSA `progress(completed, total)` counts ordered batches including the pack
verification pass. Wait for the call to succeed before reporting publication.
Dispatch UI updates onto the UI thread. Errors throw exceptions, including
`BudgetError` for output limits.

## Build and test

On Windows and Linux link the CMake target `mica_viewer`. Enable
`BUILD_TESTING` and run `ctest -R '^(viewer_|mica_cli_)' --output-on-failure`
in the build tree. A Linux CUDA runner also sets `MICA_TEST_CUDA=ON`.

On Apple silicon use the normal macOS prerequisites. Run the two CPU
tests below. For Metal use `MICA_VIEWER_TESTS=1 make build`, change the
binary directory to `build/bin` and replace the final `cpu` argument
in each command with `metal`.

```sh
MICA_VIEWER_TESTS=1 make build-cpu
bin=build/cpu/bin
python3 -B tests/cross_platform/test_viewer.py "$bin/shc" "$bin/test_gsa_viewer" "$bin/test_gsc_viewer" cpu
python3 -B tests/cross_platform/mica_cli.py "$bin/mica" "$bin/shc" "$bin/shpack" --backend cpu
```
