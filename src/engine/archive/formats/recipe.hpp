#pragma once
#include "formats.hpp"
#include "../../common/image_limits.hpp"
#include "../../common/image_bytes.hpp"
#include <cstddef>
#include <cstring>
#include <stdexcept>

// Shared framing for the P1, A1 and W1 original-file recipes. Callers
// validate the outer size and checksum through identify() and restore().
namespace shp::recipes {
constexpr size_t maxFile = maxImageSourceBytes;
constexpr size_t maxMeta = 4u * 1024 * 1024;
inline bool sizeOK(uint32_t w, uint32_t h) {
    return shlimit::dimensions(w,h);
}
inline void check(bool ok) {
    if (!ok) throw std::runtime_error("Invalid or unsupported picture recipe");
}
using image_bytes::be;
using image_bytes::le;
using image_bytes::tag;

uint32_t crc(const uint8_t* data,size_t size);
inline void put(Bytes& b, uint32_t n) {
    for (int k=0; k<4; ++k) b.push_back(uint8_t(n >> (8*k)));
}
inline void text(Bytes& b, const char* s) {
    b.insert(b.end(), s, s+4);
}
struct Reader {
    const Bytes& b;
    size_t at;
    size_t left() const { return b.size()-at; }
    const uint8_t* take(size_t n) {
        check(n <= left());
        auto result = b.data()+at;
        at += n;
        return result;
    }
    uint32_t number() { return le(take(4)); }
};

// The recipe keeps the original metadata and verification fields. The actual
// image payload is always regenerated from RGB with a fixed encoder preset.
inline Bytes header(uint8_t format, uint8_t preset, const Bytes& file) {
    Bytes r{format, 1, preset};
    put(r, uint32_t(file.size()));
    put(r, crc(file.data(), file.size()));
    return r;
}
constexpr size_t head = 11;

Bytes webRestore(const Picture& image,const Bytes& recipe);
bool webIdentify(const Bytes& file,Picture& image,Bytes& recipe,std::chrono::steady_clock::time_point until);
// zlib-ng and zlib expose distinct C interfaces. This bridge uses only
// ordinary byte buffers, keeping each library's types local to its source.
#ifdef SHP_PNG_NG
Bytes ngRows(const Bytes& raw,size_t stride,size_t length,int level,int strategy,int memory,const Bytes* expected);
#endif
Bytes pngRestore(const Picture& image,const Bytes& recipe);
bool pngIdentify(const Bytes& file,Picture& image,Bytes& recipe,Bytes* decodedRgba);
}
