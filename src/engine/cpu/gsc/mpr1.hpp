#pragma once
#include "../../gpu/common/runtime/types.hpp"
#include <functional>

namespace mica::gsc::cpu::mpr1 {
// Native C++ MPR1, independent of GPU drivers and SDKs. Pixels contain
// exactly the packed, unassociated source bytes. IDAT is the concatenation
// of the original PNG IDAT data fields, including the zlib framing.
struct Capture { Bytes pixels; Bytes recipe; };

// An empty recipe means that a valid input exceeds the existing MPR1
// representation limits. Pixels remain available in this case. Invalid
// inputs throw Error; replay never falls back to an unrelated backend.
// When provided, the archive encoder can measure the predicted frame once
// after unfiltering and before replay. Other streams keep the normal depth.
using DepthHint = std::function<U(const Bytes&)>;
Capture capture(const Bytes& idat, U width, U height, U channels, const DepthHint& hint = {});
Bytes decodePixels(const Bytes& idat, U width, U height, U channels);
Bytes replay(const Bytes& pixels, const Bytes& recipe, U width, U height,
             U channels, U expectedIdatBytes);
// Shared archive/pixel codec integration entrypoints.
Bytes encode(const Bytes& idat, U width, U height, U channels, Bytes& pixels);
Bytes decode(const Bytes& pixels, U width, U height, U channels,
             const Bytes& recipe, U expectedIdatBytes);
}
