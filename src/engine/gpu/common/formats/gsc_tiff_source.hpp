#pragma once
#include "gsc_source_layout.hpp"
#include "gsc1.hpp"
#include "tiff_layout.hpp"
#include <optional>

namespace mica::gsc {
class PngBatches;
namespace source {
using TiffDigest=std::array<Byte,32>;
struct TiffPrepared {
    Header header;
    tiff::Plan plan;
};
struct TiffReplay {
    Header header;
    tiff::Layout layout;
    size_t shellAt=0,shellBytes=0,frameAt=0,frameBytes=0;
    std::vector<mica_png::Span> assembly;
};
// CPU producer: bounded IFD parsing, exact metadata shell, original SHA.
// GSA passes its already computed per-file SHA to avoid hashing twice.
std::optional<TiffPrepared> prepareTiff(const Bytes& input,const TiffDigest* digest=nullptr);
// Device owner: existing shared GPU span gather, spatial/byte raster codec,
// GPU verification. Return empty for no net savings or allocation budget only.
Bytes tryTiffRaster(Codec& codec,PngBatches& scratch,const Bytes& input,
                    const TiffPrepared& prepared,bool fast);
// CPU sink: assemble the profitable wire record using the already prepared
// shell and the verified GPU frame. No heavy copy on the device owner.
Bytes finishTiffRecipe(const TiffPrepared& prepared,const Bytes& frame);
// CPU sink: exact opaque fallback using the already calculated producer SHA.
Bytes storeTiffFallback(const Bytes& input,const TiffPrepared& prepared);
// CPU producer validates all recipe ranges and the inner frame shape before
// any GPU dispatch. GSA must also compare the source header to its index.
TiffReplay inspectTiffRecipe(const Bytes& stream,U original=0,const TiffDigest* digest=nullptr);
// Device owner: inner raster decode and exact shell/raster GPU scatter.
Bytes restoreTiffRecipe(Codec& codec,PngBatches& scratch,const Bytes& stream,const TiffReplay& plan);
// CPU sink: reconstructed TIFF geometry/strip mapping and original SHA.
// GSA independently hashes every byte in its ordered file sink; pass false
// there only after checking the recipe SHA against the archive index.
void validateTiffOriginal(const Bytes& data,const TiffReplay& plan,bool hash=true);
}
}

