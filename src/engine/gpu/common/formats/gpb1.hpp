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
    bool fast;
#ifdef MICA_GSC_DEVICE
    struct Scratch {
        Context& ctx;
        png::Codec pngCodec{ctx};
        Buffer payload{ctx}, canvas{ctx};
        explicit Scratch(Context& device):ctx(device) {}
    };
    std::unique_ptr<Scratch> gpu;
#endif
    Bytes idat, recipes;
    void release();
    bool tryEncode(const std::vector<Bytes>& inputs, Bytes& encoded);
public:
    explicit PngBatches(Codec& frames, bool quick = false)
        : codec(frames), fast(quick) {
#ifdef MICA_GSC_DEVICE
        if (!frames.onCpu()) gpu=std::make_unique<Scratch>(frames.device());
#endif
    }
    static bool fastByteBatch(Wide bytes, U rows);
    static bool pipeline(bool fast);
    void makeRoom(size_t required);
    bool encode(const std::vector<Bytes>& inputs, Bytes& encoded);
    std::vector<Bytes> decode(const Bytes& encoded, const std::vector<U>& expectedSizes);
};
}
