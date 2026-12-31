#include "gpu_zstd.hpp"
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include <memory>

namespace shp {
namespace {
constexpr uint32_t lowMask=(1u<<21)-1;

bool collect(const Bytes& bytes,const zstdgpu::Config& cfg,const uint32_t* hits,
             std::vector<ZSTD_Sequence>& seqs) {
    // Keep disjoint sequences, skip weak matches before a longer one, and
    // extend long matches here to cap work at each speculative GPU position.
    const auto n=cfg.n;
    uint32_t anchor=0;
    seqs.reserve(n/12);
    for (uint32_t i=1;i+4<=n;) {
        uint32_t len=hits[i]>>21, off=hits[i]&lowMask;
        if (!len) {++i;continue;}
        if (!off || off>i || len<4 || len>n-i) return false;
        if (len<cfg.maxMatch && ((hits[i+1]>>21)>len+1 ||
            (cfg.depth>2 && (hits[i+2]>>21)>len+2))) {++i;continue;}
        uint32_t end=i+len;
        if (len==cfg.maxMatch) while (end<n && bytes[end]==bytes[end-off]) ++end;
        while (i>anchor && i>off && bytes[i-1]==bytes[i-1-off]) --i;
        seqs.push_back({off,i-anchor,end-i,0});
        anchor=i=end;
    }
    return true;
}

bool encode(const Bytes& in,Bytes& out,int level) {
    const uint32_t nBytes=uint32_t(in.size());
    const zstdgpu::Config cfg{nBytes,((nBytes+1023)/1024)*2048,level<4?2u:6u,level<4?24u:48u};
    std::vector<ZSTD_Sequence> seqs;
    if (!zstdgpu::matches(in,cfg,[&](const uint32_t* hits) {
        return collect(in,cfg,hits,seqs);
    })) return false;
    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> ctx(ZSTD_createCCtx(),ZSTD_freeCCtx);
    if (!ctx) return false;
    auto set=[&](ZSTD_cParameter param,int value) {
        return !ZSTD_isError(ZSTD_CCtx_setParameter(ctx.get(),param,value));
    };
    if (!set(ZSTD_c_compressionLevel,level) || !set(ZSTD_c_windowLog,21) ||
        !set(ZSTD_c_minMatch,4) || !set(ZSTD_c_validateSequences,1) ||
        !set(ZSTD_c_blockDelimiters,ZSTD_sf_noBlockDelimiters)) return false;
    Bytes frame(ZSTD_compressBound(in.size()));
    size_t n=ZSTD_compressSequences(ctx.get(),frame.data(),frame.size(),
                                    seqs.data(),seqs.size(),in.data(),in.size());
    if (ZSTD_isError(n)) return false;
    frame.resize(n);
    Bytes verify(in.size());
    auto got=ZSTD_decompress(verify.data(),verify.size(),frame.data(),frame.size());
    if (ZSTD_isError(got) || got!=in.size() || verify!=in) return false;
    out.swap(frame);
    return true;
}
}

bool gpuZstd(const Bytes& input,Bytes& out,int level) {
    if (&input==&out || input.size()<262144 || input.size()>2097152 || level<1 || level>19)
        return false;
    try { return encode(input,out,level); } catch (...) { return false; }
}
}
