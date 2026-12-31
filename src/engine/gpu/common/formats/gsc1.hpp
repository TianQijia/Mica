#pragma once
#include "../runtime/driver.hpp"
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

class Codec {
    Context ctx;
    HostBuffer encodedHost{ctx}, decodedHost{ctx};
    Buffer crcTable{ctx}, sums{ctx}, status{ctx}, raw{ctx}, transformed{ctx};
    Buffer slots{ctx}, sizes{ctx}, packet{ctx}, palette{ctx}, indices{ctx};
    Buffer model{ctx}, lookup{ctx};
    Buffer features{ctx}, stats{ctx};
    void crc(Device src, U n, Device length, Device dest, Device error = 0);
    void fit(Device src, U w, U h, U channels, Device coeff, Device records, Device hist);
    View encode(U size, U w, U h, U channels, U stride,
                Preset preset = Preset::normal, Device raster = 0);
    void restoreFrame(const Frame& frame, Device input, U bytes, Device dest, Device error);
    Device restore(const Frame& frame, const Byte* data, size_t length, View* result = nullptr);
public:
    Codec();
    const Context& context() const { return ctx; }
    Context& device() { return ctx; }
    void releaseScratch() noexcept;
    Bytes encodeRaster(Device input, U w, U h, U c, bool allowFit);
    struct Raster {
        View frame;
        Device dest;
        U width, height, channels;
    };
    void decodeRasters(const std::vector<Raster>& rasters);
    Bytes encodePng(const Bytes& file, Preset preset = Preset::normal);
    Bytes decodePng(const Bytes& stream);
    View encodeImage(const Byte* data, U width, U height, U channels, U stride = 0,
                     Preset preset = Preset::normal);
    View decodeImage(const Byte* data, size_t length);
    Bytes encodeBytes(const Byte* data, size_t size);
    Bytes decode(const Byte* data, size_t length);
    void verify(const Byte* data, size_t length);
};
}
