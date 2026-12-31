#pragma once
#include "codec.hpp"
#include "png_codec.hpp"

namespace mica::cuda {
// GPB1 groups whole original files. A zero directory word denotes the original
// bytes. A positive word gives the size of the PNG shell, recipe and frame.
std::vector<U> pngBatchLengths(const Byte* header, size_t available, size_t stored,
                               const std::vector<U>& expectedSizes);
// One session per archive operation. Reserve scratch lazily and reuse it
// across batches; no global CUDA state or cache survives the operation.
class PngBatches {
    Codec& codec;
    Context& ctx;
    bool fast;
    png::Codec pngCodec{ctx};
    Buffer payload{ctx}, canvas{ctx};
    Bytes idat, recipes;
    void release();
    bool tryEncode(const std::vector<Bytes>& inputs, Bytes& encoded);
public:
    explicit PngBatches(Codec& frames, bool quick = false)
        : codec(frames), ctx(frames.device()), fast(quick) {}
    // Amortize a separate raster launch only on substantial streams or
    // those not yet compressed. The latter includes stored tiny PNGs.
    static bool preferBytes(Wide bytes, U rows) {
        return bytes < rows && (bytes <= (128u << 10) || bytes * 5 < rows);
    }
    void makeRoom(size_t required);
    bool encode(const std::vector<Bytes>& inputs, Bytes& encoded);
    std::vector<Bytes> decode(const Bytes& encoded, const std::vector<U>& expectedSizes);
};
}
