#pragma once
#include <cstdint>
namespace gsc_metal {
// Restrict the additional predictor work to large, compressed true-colour
// rasters. Tiny images, highly compact images, high-effort zlib matches and
// the requested fast preset retain the original selection thresholds.
inline constexpr bool fitArchiveRaster(unsigned channels, unsigned bytes,
                                       unsigned pixels, bool fast, bool longest) {
    return !fast && !longest && (channels == 3 || channels == 4) &&
           bytes >= 512u*1024 && bytes < pixels &&
           uint64_t(bytes)*100 >= uint64_t(pixels)*8;
}
} // namespace gsc_metal
