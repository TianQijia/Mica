#pragma once

// Shared by the host, NVRTC and Metal. This header has no platform or
// CUDA SDK includes. Changing any of these values changes the GSC1 stream.
#ifdef __METAL_VERSION__
#define GSC_CONSTANT constant constexpr
#else
#define GSC_CONSTANT constexpr
#endif
namespace gsc_layout {
GSC_CONSTANT unsigned magic = 0x31435347u;
GSC_CONSTANT unsigned headerBytes = 44, chunkBytes = 16384;
GSC_CONSTANT unsigned medWidth = 128, fitWidth = 512, rows = 32;
GSC_CONSTANT unsigned channels = 3, groups = 32, taps = 12;
GSC_CONSTANT unsigned coefficientBytes = channels * groups * taps * 2;
GSC_CONSTANT unsigned greenContexts = 110, models = greenContexts + 140;
GSC_CONSTANT unsigned alphabet = 18, precision = 12;
enum Mode : unsigned { bytes, tiled, palette, predictive, indexed, regression };
static_assert(models < 255 && greenContexts < 128, "Residual records must leave the skip value free");
}
#undef GSC_CONSTANT
