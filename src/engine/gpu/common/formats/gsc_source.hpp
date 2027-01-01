#pragma once
#include "gsc_source_layout.hpp"
#include "gsc1.hpp"
#include "gsc_tiff_source.hpp"
#include "verification.hpp"
#include <memory>

namespace mica::gsc {
class PngBatches;
namespace source {
// GSA reuses the complete GSC1BMP1 method-3 contract. Unsupported inputs
// and unprofitable/device-budget-limited trials return an empty packet;
// failed GPU integrity checks still abort the writer.
Bytes tryBmpRecipe(Codec& codec,PngBatches& scratch,const Bytes& input,bool fast,
                   const OriginalDigest* digest=nullptr,const ReadOptions& task={});
Bytes storeBmpSource(const Bytes& input,const OriginalDigest* digest=nullptr);
Bytes restoreStoredBmpSource(const Bytes& stream,U original,const std::array<Byte,32>& digest);
Bytes restoreBmpSource(Codec& codec,PngBatches& scratch,const Bytes& stream,U original,
                       const std::array<Byte,32>& digest,const ReadOptions& task={});
Preview previewBmp(Codec& codec, const Bytes& stream, U original,
                   const std::array<Byte,32>& digest, const ReadOptions& options);
void validateOriginal(const Header& expected, const Bytes& original);

// One session per CLI batch; GPU recipe construction and replay are the same
// implementation used by GSA1. The returned frames never depend on neighbours.
class Session {
    Codec& codec;
    bool fast;
    std::unique_ptr<PngBatches> batches;
public:
    explicit Session(Codec& device,bool quick=false);
    ~Session();
    void release();
    Bytes encodeTiff(const Bytes& input,const TiffPrepared& prepared);
    Bytes decodeTiff(const Bytes& stream,const TiffReplay& plan);
    std::vector<Bytes> encode(const std::vector<Bytes>& input);
    std::vector<Bytes> decode(const std::vector<Bytes>& streams);
    // A trial can be retried or discarded. Only the caller can mark a
    // file complete after its final packet has been saved.
    using EncodeStep=std::function<void(size_t slot,const char* label,double fraction)>;
    // A precomputed digest is valid only for a single immutable input.
    std::vector<Bytes> encode(const std::vector<Bytes>& input,const ReadOptions& task,
                              const OriginalDigest* single=nullptr,const EncodeStep& step={});
    std::vector<Bytes> decode(const std::vector<Bytes>& streams,const ReadOptions& task);
};
}
}
