// SHPACK1 dispatch for byte-exact image recipes.
#include "recipe.hpp"
#include <zlib.h>

namespace shp {
uint32_t recipes::crc(const uint8_t* p,size_t size) {
    return uint32_t(crc32(0,p,uInt(size)));
}

Bytes restore(const Picture& p, const Bytes& recipe) {
    using namespace recipes;
    check(sizeOK(p.w,p.h) && p.rgb.size() == size_t(p.w)*p.h*3);
    check(recipe.size() >= head && recipe.size() <= maxMeta+1024*1024 &&
          recipe[1] == 1 && le(recipe.data()+3) <= maxFile);
    Bytes result;
    if (recipe[0] == 'W') result = webRestore(p,recipe);
    else if (recipe[0] == 'P' || recipe[0] == 'A') result = pngRestore(p,recipe);
    else throw std::runtime_error("Unknown picture recipe");
    if (result.size() != le(recipe.data()+3) || crc(result.data(),result.size()) != le(recipe.data()+7))
        throw std::runtime_error("Reconstructed file mismatch. Check image codec version.");
    return result;
}

bool identify(const Bytes& file, Picture& p, Bytes& recipe, std::chrono::steady_clock::time_point until,
              Bytes* decodedRgba) {
    using namespace recipes;
    p = {};
    recipe.clear();
    if (file.size() < 12 || file.size() > maxFile) return false;
    try {
        if (webIdentify(file,p,recipe,until)) return true;
        if (pngIdentify(file,p,recipe,decodedRgba)) return true;
    } catch (const std::runtime_error&) { /* Use the ordinary byte stream. */ }
    p = {};
    recipe.clear();
    return false;
}
}
