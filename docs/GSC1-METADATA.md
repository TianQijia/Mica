# GSC1 standalone PNG metadata (GSM1)

This is the shared CUDA and Metal host-side contract. The GPU raster bitstream
and GSA1 archive raster records do not change. A newer reader still reads all
original bare GSC1 frames. A GSC1 file containing a GSM1 extension needs a
reader supporting this extension; an older reader rejects it rather than
silently discarding metadata.

## Layout

After the existing GSC1 raster frame including its trailing CRC-32, optionally
append these bytes; a metadata-free file has no suffix and no new overhead.

| Offset in suffix | Type | Description |
|---:|---|---|
| 0 | 4 bytes | ASCII `GSM1` |
| 4 | u32 LE | Total byte length of exact PNG chunks preceding IDAT |
| 8 | u32 LE | Total byte length of exact PNG chunks following IDAT |
| 12 | pre length | Full PNG chunks: original big-endian length, type, data, CRC |
| 12 + pre length | post length | Full chunks following IDAT |
| 12 + pre length + post length | u32 LE | CRC-32/ISO-HDLC over the preceding raster CRC (4 bytes) and the suffix up through the chunk data |

The two sections together must be nonempty. The complete stream and restored
PNG (including metadata) each remain limited to 512 MiB. Verify every chunk's
CRC and bounds, the suffix CRC, and the ordinary GPU-verified frame and
raster checksums. The metadata is opaque and never passed to GPU entropy
kernels. No decompression of ICC, compressed text or other metadata is needed.

## Policy

Preserve exact compatible chunks and their order relative to IDAT by default.
EXIF including GPS, orientation, thumbnails and timestamps, text and XMP,
color profile and other color information, physical dimensions, time, and
safe-to-copy private ancillary chunks are not stripped. These are raw chunk
bytes, not a claim to interpret or validate every embedded metadata format.
The output is always RGB8/RGBA8. A truecolor suggested palette may be retained;
the palette and transparency chunks used to construct actual pixels need not
survive an indexed/gray to RGB(A) conversion.

The PNG [specification (third edition)](https://www.w3.org/TR/png-3/) §§5.6,
11.3, 14.2 governs copy safety. A grayscale ICC profile, color-layout
dependent sBIT or bKGD that does not match the new output layout, palette
histogram without a compatible palette, unknown unsafe-to-copy ancillary
chunk or animated image cannot be safely emitted unchanged. Refuse standalone
GSC packing rather than silently lose or misrepresent those chunks. GSA is
the existing byte-exact alternative, preserving all original PNG structure
and metadata, including unsupported forms. Converting those specific
metadata fields and preserving original grayscale/indexed color layout are
future work. For privacy-sensitive sharing, review the retained GPS and
EXIF data before sharing the output.

## Validation

The shared host contract has no GPU dependency:

```sh
c++ -std=c++17 -O2 -Wall -Wextra -Werror tests/gpu/gsc_png_metadata.cpp -o /tmp/mica-meta
/tmp/mica-meta
```

The native interop test uses real CUDA or Metal through the shc CLI and checks
both presets, restored pixel bytes and exact metadata chunks, and rejection
of corrupted suffixes. Old hardware exchange fixtures remain unchanged.
There is no assertion that host-only tests establish GPU performance or native
device interoperability; run the native tests on devices before claiming it.
