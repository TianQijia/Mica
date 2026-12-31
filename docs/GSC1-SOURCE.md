# GSC1 original-PNG preservation (SRC1)

The default standalone `.gsc` writer preserves the **original PNG bytes**. It
uses the same GPB1/MPR1 CUDA and Metal replay as GSA1; the single-image
extension and leading GSC1 signature do not change. The previous raster-only
GSC1 streams remain readable, and `--pixels` explicitly requests that
older smaller pixel-preserving mode (with GSM1 metadata and compressed PNG
export). Existing readers reject the new reserved source mode rather than
silently reconstructing a different file.

## Wire layout

All integer fields are unsigned little endian. Exactly one PNG per frame.

| Offset | Length | Field |
|---:|---:|---|
| 0 | 4 | ASCII GSC1 |
| 4 | 4 | ASCII SRC1 (reserved standalone source mode) |
| 8 | 4 | Method: 0 stored original, 1 one-member GPB1, 2 GPU GSC1 byte frame |
| 12 | 4 | Original PNG byte length |
| 16 | 4 | Payload byte length |
| 20 | 4 | Original width |
| 24 | 4 | Original height |
| 28 | 4 | Original bit depth in bits 0–7, PNG color type 8–15, interlace 16–23 |
| 32 | 4 | Decoded source row working-size bound |
| 36 | 32 | Original file SHA-256 |
| 68 | payload length | Independent payload |

Original length is at most 512 MiB. Method 0 requires identical original and
payload lengths. Methods 1 and 2 require a strict length reduction; the writer
tries them only if they also save the 68-byte envelope overhead. A fully
incompressible PNG may therefore be stored with only that 68-byte overhead.
The PNG chunk layout and CRCs are checked; after reconstruction, the original
length, SHA-256 and IHDR information must match before publication. The original
compression decisions, palette, filter bytes, IDAT chunk boundaries and
metadata are restored without recompressing decoded pixels. Unsupported GPB1
replay layouts (e.g. Adam7) are stored as source bytes or ordinary exact GPU
byte frames, not converted to an approximate PNG. Source mode validates PNG container structure, chunk CRCs, supported IHDR
geometry and the original SHA-256. A structurally valid PNG containing
invalid compressed pixel data may be retained byte-for-byte by the exact
raw/byte fallback, like GSA; that integrity check is not a claim that the
source is renderable. Use `--pixels` to demand actual GPU pixel decoding and
strict pixel validation. The supported color types, depth and size limits
remain unchanged.

## Device batching

The normal and fast presets use GSA1's existing replay selection. Multiple
inputs are grouped within 32 MiB original data / the existing 96 MiB decoded
row budget. Each GPB1 member is split into a one-member packet inside its
independent GSC. The decoder gathers independent replay members into bounded
multi-image GPU batches. Original hashes are verified even for stored
members. The grouped CLI stages the full output tree before publication and
runs bounded prefetch/writes. It does not share a dictionary between images.

```
shc pack gsc1 input.png out.gsc
shc verify out.gsc
shc unpack out.gsc restored.png
shc pack gsc1 --batch pictures frames
shc unpack --batch frames restored
shc pack gsc1 --pixels input.png pixel-only.gsc
```

The GSC original-mode benchmark must compare original file SHA-256 and
end-to-end file I/O. Historical GSC pixel-only warm and cold measurements are
not re-labelled as this source-exact mode.


## BMP1 exact original BMP (experimental)

The same .gsc extension and GSC1 signature also support 24/32-bit uncompressed
BI_RGB Windows BMPs with a DIB header of size 40, 52, 56, 108 or 124 bytes.
Compressed, indexed and BI_BITFIELDS BMPs are rejected by the standalone
writer; GSA1 remains available for arbitrary file archiving.

The BMP1 envelope reuses the 68-byte header above, with the following changes:
the marker is ASCII BMP1; method 0 stores the original file and method 3
contains a specialized raster; format holds channel count (3 or 4) in the low
byte and a top-down flag in bit 8; rows holds the exact padded raster length.
Method 3 contains two little-endian u32 lengths (original header/prefix, GSC1
raster frame), the unchanged BMP prefix, one ordinary **image** GPU frame,
and the unchanged trailing bytes. GPU compression operates over BGR/BGRX
storage order without interpreting the fourth byte as alpha. Alignment bytes,
header fields, orientation, masks/profile bytes outside the raster and trailing
data must be restored exactly. SHA-256 and geometry are checked before output.
Stored fallback applies if the full specialized record is not smaller or the
device cannot accommodate it. This format does not add a new file extension.

The standalone CLI accepts BMP by signature and supports mixed PNG/BMP
directory batches; BMP records run individually through the reused GPU
context. Batch unpack selects the extension from the source marker and rejects
colliding output names. The old --pixels path remains PNG-only. The new BMP
layout has host-side synthetic coverage; hardware throughput and CUDA/Metal
cross-decode still require native validation.

The same complete BMP1 method-3 record is used by [GSA1 kind 2](GSA1.md#bmp1--exact-bmp-reconstruction).
