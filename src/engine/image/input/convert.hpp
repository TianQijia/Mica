#pragma once
#include "../../common/picture.hpp"
#include <string>
#include <cstddef>

namespace shp {
struct RasterData { uint32_t w=0,h=0; Bytes rgba; };
// Canonical input list for both desktop tools and their CLI entry points.
const std::vector<std::string>& imageExtensions();
bool canConvert(const std::string& path);
// Raw upright scanline order, unassociated RGBA8. EXIF orientation is not
// applied. Failure means the archive should keep the source byte stream.
bool imagePixels(const Bytes& file,const std::string& path,RasterData& out,std::string& reason);
// Encode Studio's non-interlaced PNG and check it against the decoded samples.
Bytes encodePng(uint32_t w,uint32_t h,const Bytes& rgb,const Bytes& alpha);
bool verifyPng(const Bytes& file,uint32_t w,uint32_t h,const Bytes& rgb,const Bytes& alpha);
// Reversible recipes for opaque 24/32-bit uncompressed Windows BMP.
bool bmpRecipe(const Bytes& file,Picture& image,Bytes& recipe);
Bytes bmpRestore(const Picture& image,const Bytes& recipe);
}
