#pragma once
#include <cstdint>
#include <cstring>

// Four-byte fields in memory. The format parser checks the remaining
// length before reading an integer or matching a chunk identifier.
namespace shp::image_bytes {
inline uint32_t be(const uint8_t* p) {
    return uint32_t(p[0])<<24 | uint32_t(p[1])<<16 | uint32_t(p[2])<<8 | p[3];
}
inline uint32_t le(const uint8_t* p) {
    return uint32_t(p[3])<<24 | uint32_t(p[2])<<16 | uint32_t(p[1])<<8 | p[0];
}
inline bool tag(const uint8_t* p,const char* key) { return std::memcmp(p,key,4)==0; }
}
