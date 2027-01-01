#pragma once
#include "../runtime/driver.hpp"
#include "../runtime/png_layout.cuh"
#include <functional>

namespace mica::gsc::png {
// One IDAT stream per image, with its original zlib header and Adler-32.
// Non-interlaced PNG, 1..4 bytes per pixel. Use channels=1 and width equal
// to row length in bytes for packed indices. All offsets are byte offsets.
struct Image { U offset, bytes, width, height, channels; };
using mica_png::Slice;

#ifdef MICA_GSC_DEVICE
using InflateProgress=std::function<void(size_t image,U consumedBits,Wide totalBits)>;
class Codec {
    Context& ctx;
    Buffer descriptors{ctx}, canvas{ctx}, recipe{ctx}, stream{ctx};
    Buffer scanlines{ctx}, decisions{ctx}, scratch{ctx};
    size_t scratchBytes = 0;
    Device prepared = 0;
    U preparedBytes = 0;
    std::vector<Image> preparedJobs;
    std::vector<Slice> process(Device idat, U total, const std::vector<Image>& jobs, bool replay,
                               const InflateProgress& progress={});
public:
    explicit Codec(Context& context) : ctx(context) {}
    // The device results belong to this object. Do not reuse them across
    // another encode/decodePixels or release. A zero status means success.
    std::vector<Slice> decodePixels(Device idat, U total, const std::vector<Image>& jobs);
    // For archive selection, prepare once. Keep the IDAT input, jobs and
    // this instance alive and unchanged until finish. Zero entries in keep
    // do not request replay metadata. The corresponding status is nonzero.
    std::vector<Slice> prepare(Device idat, U total, const std::vector<Image>& jobs,
                               const InflateProgress& progress={});
    std::vector<Slice> finish(Device idat, U total, const std::vector<Image>& jobs, const std::vector<U>& keep);
    std::vector<Slice> encode(Device idat, U total, const std::vector<Image>& jobs);
    std::vector<U> decode(Device pixels, U pixelBytes, Device recipes, U recipeBytes,
                          const std::vector<Image>& jobs, const std::vector<Slice>& slices);
    Device pixels() const { return canvas.data(); }
    Device recipes() const { return recipe.data(); }
    Device idat() const { return stream.data(); }
    void release();
};
#endif
}
