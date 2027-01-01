#pragma once
#include "../runtime/driver.hpp"
#include "frame.hpp"
#ifdef MICA_GSC_DEVICE
#include "device_codec.hpp"
#endif
#ifdef MICA_GSC_CPU
#include "../../../cpu/gsc/codec.hpp"
#endif
#include <memory>

namespace mica::gsc {
struct ReadOptions;
// A codec owns one backend for its entire lifetime. In a combined build,
// constructing the CPU path does not instantiate a CUDA or Metal context.
class Codec {
    Backend selected;
#ifdef MICA_GSC_CPU
    std::unique_ptr<cpu::Codec> host;
#endif
#ifdef MICA_GSC_DEVICE
    std::unique_ptr<DeviceCodec> native;
#endif
    template<class Fn> decltype(auto) visit(Fn operation) {
#if defined(MICA_GSC_CPU) && defined(MICA_GSC_DEVICE)
        if (host) return operation(*host);
        return operation(*native);
#elif defined(MICA_GSC_CPU)
        return operation(*host);
#else
        return operation(*native);
#endif
    }
public:
    explicit Codec(Backend backend=environmentBackend(),unsigned jobs=0);
    Backend backend() const { return selected; }
    bool onCpu() const { return selected==Backend::cpu; }
    unsigned cpuJobs() const {
#ifdef MICA_GSC_CPU
        if (host) return host->jobs();
#endif
        return 1;
    }
    const char* name() const { return backendName(selected); }
#ifdef MICA_GSC_DEVICE
    DeviceCodec& gpu() const { check(bool(native),"No active GSC1 GPU context");return *native; }
    const Context& context() const { return gpu().context(); }
    Context& device() { return gpu().device(); }
    using Raster=DeviceCodec::Raster;
    Bytes encodeRaster(Device src,U w,U h,U c,bool fit) { return gpu().encodeRaster(src,w,h,c,fit); }
    void decodeRasters(const std::vector<Raster>& v) { gpu().decodeRasters(v); }
#endif
#ifdef MICA_GSC_CPU
    const cpu::Statistics* cpuStatistics() const { return host?&host->statistics():nullptr; }
#endif
    size_t limit() const;
    size_t devicePeak() const;
    size_t deviceBytes() const;
    void releaseScratch() noexcept;
    Bytes encodePng(const Bytes& file,Preset preset=Preset::normal);
    Bytes decodePng(const Bytes& stream);
    Bytes decodePng(const Bytes& stream,const ReadOptions& task);
    View encodeImage(const Byte* pixels,U w,U h,U channels,U stride=0,Preset preset=Preset::normal);
    View decodeImage(const Byte* data,size_t length);
    Bytes encodeBytes(const Byte* data,size_t length);
    Bytes decode(const Byte* data,size_t length);
    void verify(const Byte* data,size_t length);
};
} // namespace mica::gsc
