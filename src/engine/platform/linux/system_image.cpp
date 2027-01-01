#include "../system_image.hpp"

namespace shp::system_image {
// The shared readers handle PNG, JPEG, JPEG XL, WebP and uncompressed BMP.
// Original-file archives preserve any input without an OS pixel decoder.
void decode(const Bytes&, Raster&) {
    throw std::runtime_error("Linux has no system decoder for this image. Archive the original with shpack.");
}
}
