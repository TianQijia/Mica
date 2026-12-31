#pragma once
// Tightly packed descriptors exchanged by the host, DEFLATE and PNG kernels.
// All byte offsets are relative to one submitted batch.
namespace mica_png {
struct Job { unsigned input, bytes, output, size, index, capacity; };
struct Plane { unsigned filtered, pixels, filters, width, height, channels; };
struct Status { unsigned code, count, tokens, bits; };
struct Slice { unsigned status, pixelOffset, recipeOffset, recipeBytes; };
// Bit offsets start at BFINAL after the zlib header. [begin, body) is
// verbatim. [source, limit) describes this block's filtered output.
struct Block { unsigned begin, body, end, source, limit; };
struct Forecast { unsigned kind, depth, lazy, level; };
struct Span { unsigned source, destination, bytes, idat; };
struct Chunk { unsigned offset, size, idat; };
struct Pass { unsigned base, width, height, x, y, dx, dy; };
static_assert(sizeof(Job)==24 && sizeof(Plane)==24 && sizeof(Status)==16 &&
              sizeof(Slice)==16 && sizeof(Block)==20 && sizeof(Forecast)==16 &&
              sizeof(Span)==16 && sizeof(Chunk)==12 && sizeof(Pass)==28, "PNG batch layout mismatch");
}
