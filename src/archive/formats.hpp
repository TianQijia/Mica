#pragma once
#include <cstdint>
#include <vector>
#include <chrono>

namespace shp {
using Bytes = std::vector<uint8_t>;
struct Picture { uint32_t w=0,h=0; Bytes rgb; };

// True only after confirming that restore(p,recipe) reproduces file exactly.
// Unsupported / unmatched inputs are meant to be archived as ordinary files.
// A caller that can fall back to the original file may pass its validated
// RGBA buffer for PNG identification. It can be consumed even on a miss.
bool identify(const Bytes& file, Picture& p, Bytes& recipe,
              std::chrono::steady_clock::time_point until=std::chrono::steady_clock::time_point::max(),
              Bytes* decodedRgba=nullptr);
Bytes restore(const Picture& p, const Bytes& recipe);
}
