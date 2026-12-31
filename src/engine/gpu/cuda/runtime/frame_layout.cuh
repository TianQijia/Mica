#pragma once

// Shared by the Windows host and NVRTC. This header has no platform or
// CUDA SDK includes. Changing any of these values changes the GSC1 stream.
namespace gsc_layout {
constexpr unsigned magic = 0x31435347u;
constexpr unsigned headerBytes = 44, chunkBytes = 16384;
constexpr unsigned medWidth = 128, fitWidth = 512, rows = 32;
constexpr unsigned channels = 3, groups = 32, taps = 12;
constexpr unsigned coefficientBytes = channels * groups * taps * 2;
constexpr unsigned greenContexts = 110, models = greenContexts + 140;
constexpr unsigned alphabet = 18, precision = 12;
enum Mode : unsigned { bytes, tiled, palette, predictive, indexed, regression };
static_assert(models < 255 && greenContexts < 128, "Residual records must leave the skip value free");
}
