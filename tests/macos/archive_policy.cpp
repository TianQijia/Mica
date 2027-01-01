#include "../../src/engine/gpu/common/formats/png_archive_policy.hpp"

using mica::gsc::png::fitArchiveRaster;
constexpr unsigned oneMiB = 1u << 20;
static_assert(fitArchiveRaster(3,oneMiB,8*oneMiB,false,false));
static_assert(fitArchiveRaster(4,oneMiB/2,oneMiB,false,false));
static_assert(!fitArchiveRaster(3,oneMiB/2-1,oneMiB,false,false));
static_assert(!fitArchiveRaster(4,oneMiB,16*oneMiB,false,false));
static_assert(!fitArchiveRaster(4,oneMiB,oneMiB,false,false));
static_assert(!fitArchiveRaster(4,oneMiB,4*oneMiB,true,false));
static_assert(!fitArchiveRaster(4,oneMiB,4*oneMiB,false,true));
static_assert(!fitArchiveRaster(1,oneMiB,4*oneMiB,false,false));
using mica::gsc::png::replayHint;
static_assert(replayHint(false,oneMiB,4*oneMiB,oneMiB/2)==1);
static_assert(replayHint(true,oneMiB,4*oneMiB,oneMiB*3/4)==1);
static_assert(replayHint(true,oneMiB,4*oneMiB,oneMiB/2)==32);
static_assert(replayHint(true,oneMiB,8*oneMiB,oneMiB/2)==24);
static_assert(replayHint(true,oneMiB,12*oneMiB,oneMiB/2)==1);
