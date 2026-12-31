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
    png::Codec pngCodec{ctx};
    Buffer payload{ctx}, canvas{ctx};
    Bytes idat, recipes;
    void release();
    bool tryEncode(const std::vector<Bytes>& inputs, Bytes& encoded);
public:
    explicit PngBatches(Codec& frames) : codec(frames), ctx(frames.device()) {}
    void makeRoom(size_t required);
    bool encode(const std::vector<Bytes>& inputs, Bytes& encoded);
    std::vector<Bytes> decode(const Bytes& encoded, const std::vector<U>& expectedSizes);
};
}
