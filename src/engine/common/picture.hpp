#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

// Input readers, archive records and prediction backends exchange the same
// byte buffers. A Picture is tightly packed RGB8, without a file container.
namespace shp {
using Bytes=std::vector<std::uint8_t>;
struct Picture { std::uint32_t w=0,h=0; Bytes rgb; };
inline constexpr std::size_t maxImageSourceBytes=512u*1024*1024;
}
