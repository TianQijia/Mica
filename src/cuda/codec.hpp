#pragma once
#include "driver.hpp"

namespace mica::cuda {
// All fields are little-endian. For a byte frame the dimensions are zero.
// The first 44 bytes are followed by optional model data, offsets[blocks+1],
// a compacted payload and a trailing CRC-32 over all preceding bytes.
struct Frame {
    U magic, mode, size, width, height, stride, channels, blocks, aux, payload, checksum;
    static constexpr U signature = 0x31435347;
    enum : U { bytes, tiled, palette, predictive, indexed, regression };
    static Frame read(const Byte* data, size_t length);
    U bits() const;
    U symbols() const;
    size_t offset() const { return sizeof(Frame) + size_t(aux); }
    size_t body() const { return offset() + 4 * (size_t(blocks) + 1); }
};
static_assert(sizeof(Frame) == 44);

// Non-owning, contiguous host data. An encoded view survives decode and
// verify calls, up to the next encode. Raster views last until the next
// raster download. A client retaining several results can call copy().
struct View {
    const Byte* data;
    size_t size;
    Bytes copy() const { return size ? Bytes(data, data+size) : Bytes{}; }
};

class HostBuffer {
    Context& ctx;
    Byte* pinned = nullptr;
    size_t reserved = 0;
    Bytes pageable;
    void reset() noexcept;
public:
    explicit HostBuffer(Context& context) : ctx(context) {}
    HostBuffer(const HostBuffer&) = delete;
    HostBuffer& operator=(const HostBuffer&) = delete;
    ~HostBuffer() { reset(); }
    bool owns(const Byte* p, size_t n) const { return pinned && p == pinned && n <= reserved; }
    View read(Device src, size_t n, Device flag = 0, U* result = nullptr);
};

class Codec {
    Context cuda;
    bool fitting;
    HostBuffer encodedHost{cuda}, decodedHost{cuda};
    Buffer crcTable{cuda}, sums{cuda}, status{cuda}, raw{cuda}, transformed{cuda};
    Buffer slots{cuda}, sizes{cuda}, packet{cuda}, palette{cuda}, indices{cuda};
    Buffer model{cuda}, lookup{cuda};
    Buffer features{cuda}, stats{cuda};
    void crc(Device src, U n, Device length, Device dest, Device error = 0);
    void fit(Device src, U w, U h, U channels, Device coeff, Device records, Device hist);
    View encode(U size, U w, U h, U channels, U stride, bool fitImage = true, bool archive = false);
    Device restore(const Frame& frame, const Byte* data, size_t length, View* result = nullptr);
public:
    explicit Codec(bool fitImages = true);
    const Context& context() const { return cuda; }
    Context& device() { return cuda; }
    void releaseScratch() noexcept;
    Bytes encodeRaster(Device input, U w, U h, U c);
    void decodeRaster(const Byte* stream, size_t length, Device dest, U w, U h, U c);
    Bytes encodePng(const Bytes& file);
    Bytes decodePng(const Bytes& stream);
    View encodeImage(const Byte* data, U width, U height, U channels, U stride = 0, bool fitImage = true);
    View decodeImage(const Byte* data, size_t length);
    Bytes encodeBytes(const Byte* data, size_t size);
    Bytes decode(const Byte* data, size_t length);
    void verify(const Byte* data, size_t length);
};
}
