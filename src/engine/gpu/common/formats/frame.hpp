#pragma once
#include "../runtime/types.hpp"
#include "../../../common/image_limits.hpp"
#include "../runtime/frame_layout.cuh"
#include "png_metadata.hpp"

namespace mica::gsc {
// All fields are little-endian. For a byte frame the dimensions are zero.
// The first 44 bytes are followed by optional model data, offsets[blocks+1],
// a compacted payload and a trailing CRC-32 over all preceding bytes.
struct Frame {
    U magic, mode, size, width, height, stride, channels, blocks, aux, payload, checksum;
    static constexpr U signature = gsc_layout::magic;
    enum : U {
        bytes = gsc_layout::bytes, tiled = gsc_layout::tiled, palette = gsc_layout::palette,
        predictive = gsc_layout::predictive, indexed = gsc_layout::indexed, regression = gsc_layout::regression
    };
    // Structural validation uses the fixed header only. Codec memory and
    // the first block offset are checked separately when loading a frame.
    static Frame readHeader(const Byte* data, size_t available, size_t length);
    static Frame read(const Byte* data, size_t length);
    // Standalone image files may carry an optional host-only metadata trailer.
    static Frame readImageFile(const Byte* data, size_t length, size_t* rasterLength = nullptr,
                               pngmeta::Trailer* metadata = nullptr);
    U bits() const;
    U symbols() const;
    size_t offset() const { return sizeof(Frame) + size_t(aux); }
    size_t body() const { return offset() + 4 * (size_t(blocks) + 1); }
};
static_assert(sizeof(Frame) == gsc_layout::headerBytes);

enum class Preset { normal, fast };

namespace wire {
constexpr U page = gsc_layout::chunkBytes;
constexpr U pitch = page + 4;
constexpr U contexts = gsc_layout::models, tokens = gsc_layout::alphabet;
constexpr U modelSize = contexts * tokens * sizeof(uint16_t);
constexpr U coefficientSize = gsc_layout::coefficientBytes;
constexpr U predWidth(U mode) { return mode == Frame::predictive ? gsc_layout::medWidth : gsc_layout::fitWidth; }
constexpr U predPitch(U mode) { return predWidth(mode) * gsc_layout::rows * 4 + 4; }
constexpr U maxBytes = 64u << 20;
constexpr U maxFrame = 512u << 20;
constexpr U groups(U n, U width = page) { return n / width + (n % width != 0); }
inline U tiles(U w, U h) { return groups(w, 64) * groups(h, 64); }
inline U regions(U w, U h, U mode) {
    return groups(w, predWidth(mode)) * groups(h, gsc_layout::rows);
}
inline U palGrid(U count) { return std::min(groups(count, 256), 256u); }
inline void validateShape(U w, U h, U c, U stride) {
    check((c == 3 || c == 4) && shlimit::dimensions(w, h) &&
          stride >= w * c && stride <= w * c + 3, "Invalid GSC1 raster");
}
inline void validateImage(U w, U h, U c, U stride, size_t source) {
    validateShape(w,h,c,stride);
    check(shlimit::fits(w, h, source), "GSC1 image exceeds the host memory budget");
}
}

inline U Frame::bits() const {
    const U colors = aux / 4;
    return colors == 1 ? 0 : colors <= 2 ? 1 : colors <= 4 ? 2 : colors <= 16 ? 4 : 8;
}

inline U Frame::symbols() const {
    if (mode == indexed) return width * height;
    return mode == palette ? U((Wide(width) * height * bits() + 7) / 8) : size;
}

inline Frame Frame::readHeader(const Byte* data, size_t available, size_t length) {
    using namespace wire;
    check(data && available >= sizeof(Frame) && length >= sizeof(Frame) + 8 && length <= maxFrame,
          "Invalid GSC1 length");
    Frame f;
    std::memcpy(&f, data, sizeof(f));
    check(f.magic == signature && f.mode <= regression, "Unknown GSC1 version or mode");
    if (f.mode == bytes) {
        check(!(f.width | f.height | f.stride | f.channels | f.aux) && f.size <= maxBytes,
              "Invalid GSC1 byte block");
    } else {
        validateShape(f.width, f.height, f.channels, f.stride);
        check(Wide(f.stride) * f.height == f.size, "Inconsistent GSC1 dimensions");
        if (f.mode == palette)
            check(f.aux >= 4 && f.aux <= 1024 && !(f.aux % 4) &&
                  f.stride == f.width * f.channels, "Invalid GSC1 palette");
        else if (f.mode == predictive || f.mode == regression) {
            const U fixed = f.mode == regression ? coefficientSize : 0;
            check(f.aux >= fixed + contexts && f.aux <= fixed + modelSize && !(f.aux % 4) &&
                  f.stride == f.width * f.channels, "Invalid GSC1 predictor");
        } else if (f.mode == indexed)
            check(f.aux >= 16 && f.aux <= 2048 && !(f.aux % 8) &&
                  f.stride == f.width * f.channels, "Invalid GSC1 indexed image");
        else check(!f.aux, "Unexpected GSC1 model");
    }
    const U symbols = f.symbols();
    U expected = f.mode >= predictive ? regions(f.width, f.height, f.mode) : groups(symbols);
    const Wide total = sizeof(Frame) + Wide(f.aux) + 4 * (Wide(f.blocks) + 1) + f.payload + 4;
    check(f.blocks == expected && f.payload <= symbols + f.blocks &&
          f.payload >= 2 * f.blocks &&
          (total == length || (f.mode != bytes && total + pngmeta::overhead + 12 <= length)),
          "Invalid GSC1 payload size");
    return f;
}

inline Frame Frame::read(const Byte* data, size_t length) {
    auto f = readHeader(data, length, length);
    check(f.body() + f.payload + 4 == length, "Invalid GSC1 payload size");
    if (f.mode != bytes)
        check(shlimit::fits(f.width, f.height, length), "GSC1 image exceeds the host memory budget");
    check(data[f.offset()] == 0 && data[f.offset() + 1] == 0 &&
          data[f.offset() + 2] == 0 && data[f.offset() + 3] == 0,
          "Invalid first GSC1 offset");
    return f;
}

inline Frame Frame::readImageFile(const Byte* data, size_t length, size_t* rasterLength,
                           pngmeta::Trailer* metadata) {
    using namespace wire;
    check(data && length >= sizeof(Frame)+8 && length <= maxFrame,"Invalid GSC1 image file length");
    Frame header;
    std::memcpy(&header,data,sizeof(header));
    const Wide body=sizeof(Frame)+Wide(header.aux)+4*(Wide(header.blocks)+1)+header.payload+4;
    check(body<=length,"Invalid GSC1 image frame length");
    auto f=Frame::read(data,size_t(body));
    if(body!=length && f.mode!=Frame::bytes)
        validateImage(f.width,f.height,f.channels,f.stride,length);
    const auto m=pngmeta::read(data,length,size_t(body),f.channels);
    if(rasterLength) *rasterLength=size_t(body);
    if(metadata) *metadata=m;
    return f;
}
} // namespace mica::gsc
