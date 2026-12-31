#pragma once
#include "gsc1.hpp"
#include "mpr1.hpp"

namespace mica::gsc {
// GPB1 groups whole original files. A zero directory word denotes the original
// bytes. A positive word gives the size of the PNG shell, recipe and frame.
std::vector<U> pngBatchLengths(const Byte* header, size_t available, size_t stored,
                               const std::vector<U>& expectedSizes);
// One session per archive operation. Reserve scratch lazily and reuse it
// across batches; no global GPU state or cache survives the operation.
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
    static bool fastByteBatch(Wide bytes, U rows);
    static bool pipeline(bool fast);
    void makeRoom(size_t required);
    bool encode(const std::vector<Bytes>& inputs, Bytes& encoded);
    std::vector<Bytes> decode(const Bytes& encoded, const std::vector<U>& expectedSizes);
};
}
