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


## IMG1 · common image originals and explicit CPU JPEG

The standalone CLI can also preserve recognizable JPEG, WebP, TIFF/BigTIFF,
GIF, AVIF, HEIC/HEIF and JPEG XL containers. This is a source-preserving
contract, not universal pixel decoding. Identification is by a bounded
signature check (including the initial ISO BMFF file-type box for AVIF/HEIF),
not by successful rendering. The original bytes, including metadata, frame
data, alpha, profiles, embedded thumbnails and trailing data, are preserved.

IMG1 reuses the 68-byte GSC source envelope with marker ASCII IMG1. Width,
height and rows are zero because opaque sources do not require raster parsing.
Format is a type ID: JPEG=1, WebP=2, TIFF=3, GIF=4, AVIF=5, HEIC=6, HEIF=7,
JPEG XL=8. Method 0 (store-original) is the original source verbatim; it adds
68 bytes of envelope overhead, and is deliberately not called compression.
JPEG default may select method 4 (JER1-CPU): the existing CPU baseline JPEG
entropy replay codec, which reconstructs exact original scan and header
bytes, without IDCT or requantization. The writer requires strict savings
after the entire envelope and verifies exact replay. Unsupported JPEG variants,
unprofitable trials and --fast use method 0. WebP/GIF/AVIF/HEIF/JXL and TIFF without a profitable compatible TIF1 recipe use method 0 without wasteful generic GPU re-compression trials.
No native GPU image codec gains are claimed for IMG1.

For example:

```
shc pack gsc1 photo.jpg photo.gsc
shc info photo.gsc
shc unpack photo.gsc restored.jpg
shc pack gsc1 --fast --batch mixed-images records
shc unpack --batch records restored
```

CLI pack/info/verify show JER1-CPU or store-original explicitly (and the
batch pack reports method counts). These paths do not initialize a GPU for
standalone opaque common sources. Native TIF1 can use the GPU; PNG/BMP keep their preexisting GPU source paths.
Mixed batch names for the new formats retain the source extension before
.gsc (e.g. photo.jpeg.gsc); unpack strips .gsc if the extension matches the
record type, otherwise uses the canonical type extension. PNG/BMP retain
their historical naming; colliding output names are refused before writing.
The old --pixels option remains PNG-only. For mixed arbitrary documents
and images, use GSA1 rather than standalone GSC.

### Mixed batch CPU scheduling

GSC batch JPEG and other common-source CPU work uses a bounded worker queue
with a single independent GPU owner for PNG/BMP. --jobs N (1–8) sets a
maximum host worker budget including the device owner; jobs=1 is serial.
For pure-GPU PNG/BMP or pixel-only batches, jobs=2 permits one reader,
and jobs>=3 permits a reader and ordered writer (at most three host threads
for this pipeline). Ordered output and exact SHA validation
are retained. Single-image JPEG JER1 remains CPU-only. See the GSA1
scheduling discussion for MICA_MIXED_STATS and queue bounds. GSA default
intentionally skips the CPU JPEG trial; its --cpu-jpeg opt-in is separate.

### GPU JPEG research boundary (not implemented)

Existing JER1 is a bit-exact CPU entropy transcode of supported baseline
JPEGs. A genuine GPU path must recover quantized DCT coefficients and the
original Huffman symbol choices, not decode pixels and re-encode a visually
equivalent JPEG. Restart-marked baseline scans are the lowest-risk first
prototype: restart segments are byte-aligned, reset the DC predictors,
and provide independently decodable MCU ranges. Parallel entropy workers
can reconstruct each segment and pack exact bits, including FF00 stuffing,
padding and the original restart markers. Preserve all APP/COM tables,
scan headers, EOI and any trailing original bytes, then compare SHA-256.

Without restart markers the variable-length Huffman stream has no
independent block offsets; DC predictors also depend on prior MCUs.
A CPU preparse could collect offsets and predictor checkpoints, followed by
GPU coefficient/token processing and prefix-scan DC recovery, but the
serial preparse can erase the speed benefit. Another research direction is
parallel segment boundary discovery with reversible bit-level checkpoints.
Do not claim GPU acceleration until both the restart-segment prototype
and end-to-end original-byte reconstruction are hardware-tested. Progressive
and multi-scan JPEGs require additional independent reconstruction work.


## TIF1 · exact classic TIFF GPU reconstruction

An experimental native extension uses the unchanged GSC1 signature and
`TIF1` marker (ASCII), method 5. The 68-byte source header reuses the BMP
geometry fields: 1, 3 or 4 stored 8-bit channels in the low byte of format,
bit 8 for original big-endian TIFF, and rows = width × height × channels
(raw raster byte count). The SHA-256 covers every original file byte.

The first stage supports classic TIFF (42), little- or big-endian, one main
IFD, chunky uncompressed grayscale/RGB/RGBA, one or many strips, even
non-monotonic physical strip order. The parser bounds IFDs, metadata values,
nested EXIF/GPS/interop IFDs and thumbnail ranges; strips must be disjoint
from each other and metadata. Every byte outside the strips is stored exactly
in a shell, including IFDs, original offsets, ICC, EXIF, thumbnails,
gaps/padding and suffix data. No source color conversion or orientation
application occurs. Multi-page TIFF, LZW/Deflate/PackBits, tiled or planar
TIFF, 16-bit samples, BigTIFF, unsupported or malformed layouts and
unprofitable/budget-limited GSC trials use the explicitly opaque IMG1
store-original path. They are not reported as native image compression.

| Payload | Representation (all integers little-endian) |
|---|---|
| Strip count, shell length, raster frame length | 3 × u32 |
| Strip directory, in logical scanline order | count × (u32 original file offset, u32 strip byte count) |
| Original shell | exact bytes outside strip ranges, physical order |
| GPU GSC1 frame | RGB(A) spatial raster or grayscale byte frame |

All original offsets remain unchanged. A record is emitted only when the
complete envelope is strictly smaller than the source. At most 96 MiB source
and 64 MiB raw raster are admitted by the native standalone codec, with
additional host/device budget checks. Native GSA1 records are bounded to the
ordinary 32 MiB batch limit. The original output geometry and strip map must
match the reconstructed TIFF IFD. Legacy readers reject TIF1.

The bounded host producer validates TIFF and prepares the shell, strip
descriptors and original digest. Both CUDA and Metal use the existing
shared native `gsc_png_assemble` span-copy kernel to gather the stored
raster, existing GPU frame coders to compress/decompress its exact bytes,
and the same native GPU kernel to scatter shell plus raster into the complete
original layout. The CPU ordered writer constructs the packet; on
restoration it checks shape and original SHA-256. No CPU TIFF codec is used,
and GSA passes its reader's already calculated digest instead of hashing the
same source again. This separates TIFF preparation and verification from
the device owner in mixed batches.

```sh
shc pack gsc1 photo.tiff photo.gsc
shc info photo.gsc
shc unpack photo.gsc restored.tiff
shc pack gsc1 --batch images records
shc unpack --batch records restored
```

Native `info` reports TIF1-GPU; opaque fallback reports store-original.
Mixed batch naming retains .tif/.tiff, including its original case, before
.gsc. Use `python -B tests/cuda/test_tiff_native.py SHC SHPACK` to check
both presets, native source/archives, opaque fallback, mixed inputs, original
SHA and malformed replay. No compression-rate or speed claim follows from
these small synthetic fixtures.
