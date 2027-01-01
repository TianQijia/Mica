#pragma once
#include "../../gpu/common/formats/frame.hpp"
#include <array>

namespace mica::gsc::cpu {
struct Statistics {
    std::array<Wide,6> encoded{}, decoded{};
    Wide fits=0, samples=0, nonzero=0;
};
class Codec {
    Bytes encoded, decoded;
    Statistics counts{};
    unsigned workers;
public:
    explicit Codec(unsigned threads=1);
    const Statistics& statistics() const { return counts; }
    unsigned jobs() const { return workers; }
    View encodeImage(const Byte* pixels,U w,U h,U channels,U stride=0,Preset preset=Preset::normal);
    View decodeImage(const Byte* data,size_t n);
    Bytes encodeBytes(const Byte* input,size_t n);
    Bytes encodePng(const Bytes& input,Preset preset);
    Bytes decodePng(const Bytes& input);
    void releaseScratch() { Bytes{}.swap(encoded); Bytes{}.swap(decoded); }
};
} // namespace mica::gsc::cpu
