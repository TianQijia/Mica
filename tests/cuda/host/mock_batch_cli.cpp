// Test-only fake device: exercise the real CLI routing and filesystem
// orchestration on Linux without Metal or CUDA. The fake frame stores PNG
// bytes verbatim; this test does not exercise, emulate or validate kernels.
#include "src/frontends/cli/gsc_commands.hpp"
#include "src/engine/gpu/common/formats/gsc1.hpp"
#include "src/engine/gpu/common/formats/gsc_source.hpp"
#include "src/engine/gpu/common/formats/gpb1.hpp"
#include <iostream>
#include <cstdlib>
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
    static bool first=true;
    if(first&&std::getenv("MICA_MOCK_BUDGET_RETRY")){
        first=false;throw BudgetError("Mock cached scratch limit");
    }
    check(in.size() >= 8 && std::memcmp(in.data(), "\211PNG\r\n\032\n", 8) == 0,
        "Mock: invalid PNG");
    Bytes out; out.reserve(4+in.size()); for (auto b : {'G','S','C','1'}) out.push_back(b);
    out.insert(out.end(), in.begin(), in.end()); return out;
}
Bytes Codec::decodePng(const Bytes& stream) {
    static bool first=true;
    if(first&&std::getenv("MICA_MOCK_BUDGET_RETRY")){
        first=false;throw BudgetError("Mock cached scratch limit");
    }
    Frame::read(stream.data(), stream.size()); return Bytes(stream.begin()+4,stream.end());
}
namespace source {
Session::Session(Codec& frames,bool quick):codec(frames),fast(quick){(void)codec;(void)fast;}
Session::~Session()=default;
void Session::release(){}
// Native TIFF is exercised by actual GPU tests. This existing fake router
// does not claim to implement or emulate a TIFF device recipe.
std::optional<TiffPrepared> prepareTiff(const Bytes&,const TiffDigest*){return {};}
Bytes finishTiffRecipe(const TiffPrepared&,const Bytes&){throw Error("Mock TIFF unavailable");}
Bytes storeTiffFallback(const Bytes&,const TiffPrepared&){throw Error("Mock TIFF unavailable");}
TiffReplay inspectTiffRecipe(const Bytes&,U,const TiffDigest*){throw Error("Mock TIFF unavailable");}
void validateTiffOriginal(const Bytes&,const TiffReplay&,bool){throw Error("Mock TIFF unavailable");}
Bytes Session::encodeTiff(const Bytes&,const TiffPrepared&){throw Error("Mock TIFF unavailable");}
Bytes Session::decodeTiff(const Bytes&,const TiffReplay&){throw Error("Mock TIFF unavailable");}
static std::array<Byte,32> mockDigest(const Bytes& data){
    std::array<Byte,32> digest{};size_t i=0;
    for(auto b:data){digest[i%32]=Byte(digest[i%32]*31u+b);++i;}
    return digest;
}
// Pure host dispatch is tested independently with the real SHA/JER1
// implementation. The pre-existing mock here tests PNG batch scheduling.
#ifndef MICA_TEST_REAL_COMMON
Bytes encodeCommonImage(const Bytes&,bool){return {};}
Bytes decodeCommonImage(const Bytes&){throw Error("Mock common image source not available");}
#endif
std::vector<Bytes> Session::encode(const std::vector<Bytes>& files){
    std::vector<Bytes> result;
    for(const auto& f:files){
        check(f.size()>=57&&!std::memcmp(f.data(),"\211PNG\r\n\032\n",8),"Mock invalid PNG");
        Header h;h.method=raw;h.original=h.payload=U(f.size());h.width=h.height=h.rows=1;
        h.digest=mockDigest(f);result.push_back(h.write(f));
    }
    return result;
}
std::vector<Bytes> Session::decode(const std::vector<Bytes>& frames){
    std::vector<Bytes> result;
    for(const auto& f:frames){
        auto h=Header::read(f.data(),f.size(),f.size());
        Bytes data(f.begin()+headerBytes,f.end());
        check(mockDigest(data)==h.digest,"Mock original digest mismatch");
        result.push_back(std::move(data));
    }
    return result;
}
}
void Codec::verify(const Byte* p, size_t n) { Frame::read(p,n); }
}
int main(int argc, char** argv) {
    try { return mica::gsc::route({argv,argv+argc}).value_or(2); }
    catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
