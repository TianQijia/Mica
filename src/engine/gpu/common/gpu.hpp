#pragma once
#include "../../archive/formats/formats.hpp"

namespace shp {
// A successful call replaces prediction with (rgb - prediction) modulo 256.
// The two buffers must be distinct. On failure both outputs are unchanged;
// the caller can safely run the original CPU loop.
bool gpuDelta(const Bytes& rgb, Bytes& prediction, bool& changed);
const char* gpuDevice();
}
