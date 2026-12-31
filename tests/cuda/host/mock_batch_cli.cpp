// Test-only fake device: exercise the real CLI routing and filesystem
// orchestration on Linux without Metal or CUDA. The fake frame stores PNG
// bytes verbatim; this test does not exercise, emulate or validate kernels.
#include "src/frontends/cli/gsc_commands.hpp"
#include "src/engine/gpu/common/formats/gsc1.hpp"
#include <iostream>
namespace mica::gsc {
struct Context::Impl {};
Context::Context() { limit = 1u << 30; }
Context::~Context() = default;
void Context::discard() noexcept {}
void Buffer::reset() noexcept {}
Codec::Codec() = default;
void Codec::releaseScratch() noexcept {}
Frame Frame::read(const Byte* p, size_t n) {
    check(n >= 12 && std::memcmp(p, "GSC1\211PNG\r\n\032\n", 12) == 0, "Mock: invalid frame");
    Frame f{}; f.mode = Frame::tiled; return f;
}
Frame Frame::readImageFile(const Byte* p,size_t n,size_t* rasterLength,pngmeta::Trailer* metadata){
    if(rasterLength)*rasterLength=n;
    if(metadata)*metadata={};
    return Frame::read(p,n);
}
Bytes Codec::encodePng(const Bytes& in, Preset) {
    check(in.size() >= 8 && std::memcmp(in.data(), "\211PNG\r\n\032\n", 8) == 0,
        "Mock: invalid PNG");
    Bytes out; out.reserve(4+in.size()); for (auto b : {'G','S','C','1'}) out.push_back(b);
    out.insert(out.end(), in.begin(), in.end()); return out;
}
Bytes Codec::decodePng(const Bytes& stream) {
    Frame::read(stream.data(), stream.size()); return Bytes(stream.begin()+4,stream.end());
}
void Codec::verify(const Byte* p, size_t n) { Frame::read(p,n); }
}
int main(int argc, char** argv) {
    try { return mica::gsc::route({argv,argv+argc}).value_or(2); }
    catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
