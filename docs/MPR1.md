# MPR1 · PNG byte replay in the Metal and CUDA CLIs

The prototype takes each PNG's IDAT data fields concatenated in file order. It validates and inflates a standard zlib stream, preserves the original filter byte for every row and returns unassociated samples. Each scanline has a one-byte filter tag followed by exactly `width × channels` bytes. For packed sub-byte grayscale or palette data, width is the size of one packed row and channels is one. This preserves unused trailing bits and equal-color palette entries. Arbitrary non-IDAT bytes, original chunk sizes and CRCs are handled by the enclosing archive. Adam7 and unsupported input formats can remain original-byte records.

### Record layout

Offsets and lengths are unsigned. The header and descriptor words use little-endian 32-bit storage. No alignment padding is inserted between images.

| Byte offset | Value |
| ---: | --- |
| 0 | `MPR1` |
| 4 | Concatenated IDAT byte count including zlib framing |
| 8 | Inflated size including all filter bytes |
| 12 | Number of DEFLATE blocks |
| 16 | Predictor parameters. Bits 0–3 select the model, 4–11 bound the chain, 12–23 specify lazy matching, and 24–31 select the history profile. |
| 20 | Original CMF, FLG, unused high bits of the final compressed byte and one zero byte |
| 24 | Original four zlib trailer bytes, in their original byte order |
| 28 | Adler-32 over the entire original zlib stream |
| 32 | One original filter tag for each row, then one 16-byte descriptor per block |

Each descriptor gives the exclusive bit end including EOB, exclusive uncompressed end, exact header bit count and exclusive byte end in this recipe. Bit positions start at the first BFINAL bit after the two zlib header bytes. The first block starts at zero. Subsequent bit and output positions are the preceding block's ends. Each body starts with the original header (including the exact dynamic-tree representation or stored-block alignment) packed low bits first and zero-padded to a byte. The remaining bytes encode only differing token decisions.

A correction starts with an unsigned base-128 integer. Its upper bits give the number of raw positions since the previous correction, starting at the block's first position. Bit zero distinguishes a literal from a match. A match adds its distance minus one in the low 15 bits of a little-endian 16-bit field. Normally its length follows from the common prefix of the filtered bytes at the source and destination, capped at 258. If the high bit is set, one byte gives the explicit length minus three. Its value 255 identifies the alternate accepted spelling of length 258 using symbol 284 plus 31 extra units. The next correction counts from the next raw byte. Reconstruction rejects corrections that do not land exactly on a recovered token's first byte.

### Correctness and scheduling

The GPU tests candidate dynamic headers at every bit position. Each candidate is parsed independently, including deferred LZ references. A job may publish decoded samples only after it has an exact chain from bit zero through BFINAL with the expected size and no excess input, valid backward distances and the correct zlib checksum. An incomplete map takes a bounded, resumable device path on the same backend. Candidate order and scheduling do not affect the IDAT output. Two-dimensional PNG filter dependencies stay within one threadgroup per byte channel. The forward filter has no dependency once samples are available.

The predictor uses independent 32 KiB stripes with an ordered preceding-stripe lookup. The rank of each lane within a 32-lane mask preserves exact source order. Three- or six-byte keys, short run prediction, lazy choice and bounded search are deterministic. Each actual mismatch is corrected before replay. Canonical codes are derived from the stored original headers on the GPU, and the final bit count, every block boundary, the original filtered Adler-32 and a second checksum over the reproduced compressed stream are verified. Outer file digests remain necessary for the complete PNG.

### Deterministic token forecast

The [forecast](../src/engine/gpu/common/png/forecast.cuh) and [record and replay functions](../src/engine/gpu/common/png/recipe.cuh) are shared device code. The model is part of the experimental file format. All positions below index the uncompressed filtered bytes of one image. Let `x` be the input, `p` the current position, and `N` its byte length. Multiplication in key computation wraps modulo 2³². Predictor changes that alter decisions require another format revision.

1. Mode 0 emits only literals. For nonzero modes, if `p > 0`, at least 258 bytes remain, and the preceding byte and all four bytes at offsets 0, 4, 12, 29, 63, 127, 193 and 254 are zero, predict length 258 at distance 1. The same result applies to reduced-depth lookahead. The sparse correction list handles false positives.
2. Mode 1 predicts the longest prefix shared with the preceding position, limited to 258 bytes. A match requires at least three bytes. Position zero is a literal. Its reduced-depth lookahead has no match.
3. Modes 3 and 6 require that many bytes to remain. Read the first three as a little-endian number `t`. For mode 6, XOR `t` with the next three-byte number multiplied by `0x9e3779b1`. Multiply the result by `0x85ebca77`. XOR this new value with its unsigned right shift by 16, then keep the low 13 bits. Search prior equal keys from newest to oldest, stopping at the stored depth (at most 64 candidates). Exclude position zero and distances beyond 32,506.
4. The history profile is 6 or 9. Use a shift of 5 or 6 respectively. For every eligible prefix compute `h = (x[p] << (2*shift)) ^ (x[p+1] << shift) ^ x[p+2]`. The history rank key is `(h ^ (h >> 13)) & 8191`. For candidate `q`, its order is the count of positions in `[q,p)` with the same rank key as `p`. Splitting the calculation into stripes does not alter this value.
5. Start at a best length of mode minus one. Compare up to 258 bytes or the end of the input, accepting only strictly longer matches. If the improving candidate has order above 128 (profile 6) or 4096 (profile 9), stop without accepting it. Update best length and remember the distance unless length is three and distance exceeds 4096. Keep a separate reduced-depth winner for order at most one quarter of the limit. Stop on end of input or length at least 128 (profile 6) or 258 (profile 9).
6. A zero lazy setting accepts the current winner. For settings 16 and 259, emit a literal instead if the match is shorter than the setting and the next position's winning match is longer. Compare to the next position's reduced-depth winner once the current length reaches 8 or 32 respectively. The following position is considered independently before its own lazy choice or correction. Finally apply corrections at actual token starts. Stored blocks always copy raw bytes.

Host interface in `mica::gsc::png`

- `decodePixels` validates and returns a packed device canvas without generating a recipe.
- `encode` prepares all eligible images and writes recipes. `prepare` followed by `finish` allows the archive to discard unsuitable candidates after measuring its image codec. Keep the original device input and the same jobs until the second call.
- `decode` consumes device canvases and recipes from the supplied offsets and writes IDAT at each job's original output offset. A nonzero per-image status is a failed job. A failed decode must not be published. Encoding may keep the original file as ordinary bytes.
- The caller retains the device context. Output allocations belong to the codec object. Its `release()` method returns working and output buffers.
