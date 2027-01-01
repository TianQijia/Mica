#pragma once
#include "gsc_source_layout.hpp"
#include "gsc1.hpp"
#include "gsc_tiff_source.hpp"
#include "viewer.hpp"
#include <memory>

namespace mica::gsc {
class PngBatches;
namespace source {
// GSA reuses the complete GSC1BMP1 method-3 contract. Unsupported inputs
// and unprofitable/device-budget-limited trials return an empty packet;
// failed GPU integrity checks still abort the writer.
Bytes tryBmpRecipe(Codec& codec,PngBatches& scratch,const Bytes& input,bool fast);
Bytes storeBmpSource(const Bytes& input);
Bytes restoreStoredBmpSource(const Bytes& stream,U original,const std::array<Byte,32>& digest);
Bytes restoreBmpSource(Codec& codec,PngBatches& scratch,const Bytes& stream,U original,
                       const std::array<Byte,32>& digest);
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
};
}
}
