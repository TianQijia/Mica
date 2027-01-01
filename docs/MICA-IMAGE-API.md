# Single-image GSC1 operations

Include `gsc_viewer.hpp` and use the [viewer build instructions](MICA-VIEWER.md).
Call these synchronous C++17 functions on a worker thread. The single-file
`mica` and `shc` commands use the same implementation.

```cpp
using namespace mica::gsc;
Usage usage;
ReadOptions options;
options.backend = Backend::automatic;
options.jobs = 4;
options.usage = &usage;
options.cancelled = [&generation, ticket] { return generation.load() != ticket; };
options.onProgress = [ticket](const ProgressEvent& event) {
    postProgressToUI(ticket, ProgressEvent(event));
};

auto packed = packImage(sourcePath, newGscPath, options);
auto verified = verifyImage(newGscPath, options);
auto exported = unpackImage(newGscPath, newImagePath, options);
```

The example assumes an atomic generation counter, a captured request ticket
and an application function that queues progress on the UI thread. Keep a
separate `Usage` object alive for each in-flight call. Read it after return or
exception. Each call resets its counters, then records `backend`,
`peakDeviceBytes` and `deviceBudget` when its codec closes. Host-only work
reports CPU and zero device bytes. No device or scratch cache survives a call.

## Encoding and export

* `packImage(input, output, options, ImageMode::original, fast)` defaults
  to original preservation and `fast = false`. The encoders check their
  reversible transforms. Packing also checks the original length and SHA-256
  against the encoded header before publication.
* `packImage(input, output, options, ImageMode::pixels, fast)` accepts PNG.
  The codec compares decoded pixels to the input. Unpacking exports PNG.
  Original container bytes cannot be recovered from this mode.
* `unpackImage(input, output, options)` reads the record type from the file.
  Source records recover the exact original and check its SHA-256. Raster
  records check the frame and export PNG with the supported metadata.
* `verifyImage(input, options)` decodes and checks the record without
  publishing any file. For opaque images this verifies the stored source
  and its digest. The native image decoder determines display support.

The three functions return `ImageResult`. Its `info` is the GSC header,
`mode` identifies original or pixels, and `extension` is the suggested
image export suffix. The caller chooses the actual output path. The result
also reports the actual `backend`, `inputBytes`, and `outputBytes` (zero for
verify). Raster records include `channels` and the SPD2 fit counters.
`ReadOptions::maxBytes` applies to retained memory results. Disk operations
and verify still enforce the existing GSC file, image and codec limits.

## Progress and cancellation

For a batch of user-selected files, `packImages(paths, newDirectory, options,
mode, fast)` checks the entire list for unsupported names and output
collisions first. The default mode preserves originals. `packDirectory`
and `unpackDirectory` process a recursive tree. Each call publishes one
new directory after all images succeed. During processing, item counts
advance after staged files are closed. The event name identifies the output
relative to the new directory. The CLI uses these same directory operations.

`packImage`, `unpackImage`, `verifyImage`, `readOriginal` and `preview` send
`ProgressEvent` objects to `onProgress` on the calling worker. Copy each
event before dispatching it to the UI. Use the backend's `percent` and
`determinate` for the progress indicator. The `phase`, `label`, `name`,
`completed`, `total` and `unit` fields give additional detail. Reading
and writing count actual bytes. A codec may verify as part of decoding.
Header inspection has no progress callback.

While `state` is `TaskState::running`, a completed phase can be followed
by further work. The backend sends one final event with `succeeded`,
`failed` or `cancelled`. Only `succeeded` reaches 100 percent. For a pixel
preview this confirms the requested pixels are ready. Use `verifyImage`
to check the complete record.

Cancellation is cooperative. A codec operation may finish before the next
checkpoint. A callback can mark the ticket stale and cause `Cancelled`.
Check the ticket again before displaying a result. Packing and unpacking
stage the output on the destination volume. Their last running event is
`Phase::publishing`, before the atomic commit. A competing output is
preserved. Cancellation or an exception before commit discards the stage.
The final success event reports `published = true` only after a new file
has been committed. Verification and memory reads leave `published` false.
The UI and CLI consume these events without adding a completion event.
