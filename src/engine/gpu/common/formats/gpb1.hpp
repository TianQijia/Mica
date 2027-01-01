#pragma once
#include "gsc1.hpp"
#include "mpr1.hpp"
#include "verification.hpp"

namespace mica::gsc {
// GPB1 groups whole original files. A zero directory word denotes the original
// bytes. A positive word gives the size of the PNG shell, recipe and frame.
std::vector<U> pngBatchLengths(const Byte* header, size_t available, size_t stored,
                               const std::vector<U>& expectedSizes);
// One session per archive operation. Reserve scratch lazily and reuse it
// across batches; no global GPU state or cache survives the operation.
class PngBatches {
public:
    enum class Encoded { inflating, pixels, frame };
    using Checkpoint=std::function<void(size_t,Encoded,double)>;
private:
    Codec& codec;
    bool fast;
    const ReadOptions* task = nullptr;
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
    bool tryEncode(const std::vector<Bytes>& inputs, Bytes& encoded,const Checkpoint& checkpoint);
    struct Request;
    std::vector<Bytes> restore(View encoded, const std::vector<U>& expectedSizes,
                               Request* request, std::vector<OriginalDigest>* digests = nullptr);
public:
    explicit PngBatches(Codec& frames, bool quick = false)
        : codec(frames), fast(quick) {
#ifdef MICA_GSC_DEVICE
        if (!frames.onCpu()) gpu=std::make_unique<Scratch>(frames.device());
#endif
    }
    static bool fastByteBatch(Wide bytes, U rows);
    static bool pipeline(bool fast);
    // Borrow only for the current operation. Detach before reusing a session.
    void track(const ReadOptions* options) { task = options; }
    void makeRoom(size_t required);
    bool encode(const std::vector<Bytes>& inputs, Bytes& encoded,const Checkpoint& checkpoint={});
    // Digests cover all complete originals in slot order, or are empty when
    // the caller must hash on the host. The caller still compares each digest.
    std::vector<Bytes> decode(const Bytes& encoded, const std::vector<U>& expectedSizes,
                              std::vector<OriginalDigest>* digests = nullptr);
    // One slot per member. Only selected slots are decoded. The caller
    // validates the original SHA-256 of every non-pixel result.
    std::vector<Preview> preview(const Bytes& encoded, const std::vector<U>& expectedSizes,
                                 const std::vector<bool>& selected, const ReadOptions& options) {
        return preview(View{encoded.data(),encoded.size()}, expectedSizes, selected, options);
    }
    std::vector<Preview> preview(View encoded, const std::vector<U>& expectedSizes,
                                 const std::vector<bool>& selected, const ReadOptions& options);
};
}
