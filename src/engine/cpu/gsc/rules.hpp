#pragma once
// Integer-only parts of the format are ordinary C++ on the host. No
// device API, lane scheduler, barriers or platform headers are needed.
#include "../../gpu/common/formats/frame.hpp"
#include <algorithm>
#include <cstdlib>
namespace gsc_math {
using Wide = std::uint64_t;
inline unsigned leadingZeros(unsigned v) {
#if defined(__GNUC__) || defined(__clang__)
    return v ? unsigned(__builtin_clz(v)) : 32;
#else
    unsigned n = 32;
    while (v) { v >>= 1; --n; }
    return n;
#endif
}
inline unsigned trailingZeros(unsigned v) {
    return v ? 31 - leadingZeros(v & (0u - v)) : 32;
}
}
namespace gsc_pred { using std::min; using std::max; using std::abs; }
namespace gsc_pal_ans { using std::min; using std::max; using std::abs; }
#define GSC_FN inline
#define GSC_CONST inline constexpr
#define GSC_LOCAL
#define GSC_GLOBAL
#include "../../gpu/common/entropy/bytes.cuh"
#include "simd.hpp"
#define GSC_HOST_SIMD
#include "../../gpu/common/image/prediction.cuh"
#undef GSC_HOST_SIMD
#include "../../gpu/common/image/palette.cuh"
#undef GSC_FN
#undef GSC_CONST
#undef GSC_LOCAL
#undef GSC_GLOBAL
