#pragma once
#include "driver.hpp"

namespace mica::cuda {
// All fields are little-endian. For a byte frame the dimensions are zero.
// The first 44 bytes are followed by optional model data, offsets[blocks+1],
// a compacted payload and a trailing CRC-32 over all preceding bytes.
struct Frame {
    U magic, mode, size, width, height, stride, channels, blocks, aux, payload, checksum;
    static constexpr U signature = 0x31435347;
    enum : U { bytes, tiled, palette, predictive, indexed };
    static Frame read(const Byte* data, size_t length);
    U bits() const;
    U symbols() const;
    size_t offset() const { return sizeof(Frame) + size_t(aux); }
    size_t body() const { return offset() + 4 * (size_t(blocks) + 1); }
};
static_assert(sizeof(Frame) == 44);

class Codec {
    Context cuda;
    Buffer crcTable{cuda}, sums{cuda}, status{cuda}, raw{cuda}, transformed{cuda};
    Buffer slots{cuda}, sizes{cuda}, packet{cuda}, palette{cuda}, indices{cuda};
    Buffer model{cuda}, lookup{cuda};
    void crc(Device src, U n, Device length, Device dest, Device error = 0);
    Bytes encode(U size, U w, U h, U channels, U stride);
    Device restore(const Frame& frame, const Byte* data, size_t length);
public:
    Codec();
    const Context& context() const { return cuda; }
    Context& device() { return cuda; }
    Bytes encodeRaster(Device input, U w, U h, U c);
    void decodeRaster(const Byte* stream, size_t length, Device dest, U w, U h, U c);
    Bytes encodePng(const Bytes& file);
    Bytes decodePng(const Bytes& stream);
    Bytes encodeImage(const Byte* data, U width, U height, U channels, U stride = 0);
    Bytes encodeBytes(const Byte* data, size_t size);
    Bytes decode(const Byte* data, size_t length);
    void verify(const Byte* data, size_t length);
};
}
