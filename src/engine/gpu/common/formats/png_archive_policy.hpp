#pragma once
#include <cstdint>
namespace mica::gsc::png {
// Restrict the additional predictor work to large, compressed true-colour
// rasters. Tiny images, highly compact images, high-effort zlib matches and
// the requested fast preset retain the original selection thresholds.
inline constexpr bool fitArchiveRaster(unsigned channels, unsigned bytes,
                                       unsigned pixels, bool fast, bool longest) {
    return !fast && !longest && (channels == 3 || channels == 4) &&
           bytes >= 512u*1024 && bytes < pixels &&
           uint64_t(bytes)*100 >= uint64_t(pixels)*8;
}

// The selection word is zero for a skipped stream, one for normal replay.
// Pass an optional depth only when the retained frame leaves enough room
// to amortize a more precise match search. No second encoding pass.
inline constexpr unsigned replayHint(bool fitted, unsigned bytes, unsigned pixels,
                                     unsigned frameBytes) {
    if (!fitted || uint64_t(frameBytes)*10 > uint64_t(bytes)*7) return 1;
    const uint64_t density = uint64_t(bytes)*100;
    if (density < uint64_t(pixels)*10 || density >= uint64_t(pixels)*40) return 1;
    return density >= uint64_t(pixels)*20 && density < uint64_t(pixels)*35 ? 32 : 24;
}
} // namespace mica::gsc::png
