#include "../../src/engine/gpu/metal/png/archive_policy.hpp"

using gsc_metal::fitArchiveRaster;
constexpr unsigned oneMiB = 1u << 20;
static_assert(fitArchiveRaster(3,oneMiB,8*oneMiB,false,false));
static_assert(fitArchiveRaster(4,oneMiB/2,oneMiB,false,false));
static_assert(!fitArchiveRaster(3,oneMiB/2-1,oneMiB,false,false));
static_assert(!fitArchiveRaster(4,oneMiB,16*oneMiB,false,false));
static_assert(!fitArchiveRaster(4,oneMiB,oneMiB,false,false));
static_assert(!fitArchiveRaster(4,oneMiB,4*oneMiB,true,false));
static_assert(!fitArchiveRaster(4,oneMiB,4*oneMiB,false,true));
static_assert(!fitArchiveRaster(1,oneMiB,4*oneMiB,false,false));
