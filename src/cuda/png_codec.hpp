#pragma once
#include "driver.hpp"

namespace mica::cuda::png {
// One IDAT stream per image, with its original zlib header and Adler-32.
// Non-interlaced PNG, 1..4 bytes per pixel. Use channels=1 and width equal
// to row length in bytes for packed indices. All offsets are byte offsets.
struct Image { U offset, bytes, width, height, channels; };
struct Slice { U status, pixelOffset, recipeOffset, recipeBytes; };

class Codec {
    Context& ctx;
    Buffer descriptors{ctx}, canvas{ctx}, recipe{ctx}, stream{ctx};
    Buffer scanlines{ctx}, decisions{ctx}, scratch{ctx};
    size_t scratchBytes = 0;
    std::vector<Slice> process(Device idat, U total, const std::vector<Image>& jobs, bool replay);
public:
    explicit Codec(Context& context) : ctx(context) {}
    // The device results belong to this object. Do not reuse them across
    // another encode/decodePixels or release. A zero status means success.
    std::vector<Slice> decodePixels(Device idat, U total, const std::vector<Image>& jobs);
    std::vector<Slice> encode(Device idat, U total, const std::vector<Image>& jobs);
    std::vector<U> decode(Device pixels, U pixelBytes, Device recipes, U recipeBytes,
                          const std::vector<Image>& jobs, const std::vector<Slice>& slices);
    Device pixels() const { return canvas.data(); }
    Device recipes() const { return recipe.data(); }
    Device idat() const { return stream.data(); }
    void release();
};
}
