#pragma once
#include "../runtime/driver.hpp"
#include "frame.hpp"

namespace mica::gsc {
struct ReadOptions;
class DeviceCodec {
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
    DeviceCodec();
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
    Bytes decodePng(const Bytes& stream,const ReadOptions& task);
    View encodeImage(const Byte* data, U width, U height, U channels, U stride = 0,
                     Preset preset = Preset::normal);
    View decodeImage(const Byte* data, size_t length);
    Bytes encodeBytes(const Byte* data, size_t size);
    Bytes decode(const Byte* data, size_t length);
    void verify(const Byte* data, size_t length);
};
}
