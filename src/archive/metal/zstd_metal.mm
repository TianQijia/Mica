#include "zstd_metal.hpp"
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <cstdio>

namespace {
using Bytes = std::vector<uint8_t>;
constexpr uint32_t lowMask = (1u<<21)-1;
// Separate 4-byte / 8-byte indexes. Atomic max on inverted positions keeps
// the earliest candidate in each shard, independent of thread scheduling.
constexpr const char source[]=R"metal(
#include <metal_stdlib>
using namespace metal;
inline uint word4(device const uchar *s, uint p) {
    return uint(s[p]) | (uint(s[p+1])<<8) | (uint(s[p+2])<<16) | (uint(s[p+3])<<24);
}
inline uint key4(uint x) {return (x*2654435761u)>>21;}
inline uint key8(uint x, uint y) {return ((x*2246822519u)^(y*3266489917u))>>17;}
kernel void index_positions(device const uchar *src [[buffer(0)]],
                            device atomic_uint *index [[buffer(1)]],
                            constant uint4& cfg [[buffer(2)]],
                            uint p [[thread_position_in_grid]]) {
    if (p+4>cfg.x) return;
    uint a=word4(src,p);
    if (p && (p&1023) && a==word4(src,p-1)) return;
    uint slot=(p>>10)*2048+key4(a);
    atomic_fetch_max_explicit(index+slot,~p,memory_order_relaxed);
    if (p+8<=cfg.x) {
        slot=cfg.y+(p>>15)*32768+key8(a,word4(src,p+4));
        atomic_fetch_max_explicit(index+slot,~p,memory_order_relaxed);
    }
}
inline uint try_match(device const uchar *src, uint p, uint q, uint key, uint stop, uint best) {
    if (q>=p || word4(src,q)!=key) return best;
    uint len=4;
    while (len+4<=stop && word4(src,q+len)==word4(src,p+len)) len+=4;
    while (len<stop && src[q+len]==src[p+len]) ++len;
    uint distance=p-q;
    if (len>(best>>21) || (len==(best>>21) && distance<(best&2097151u)))
        return (len<<21)|distance;
    return best;
}
kernel void find_matches(device const uchar *src [[buffer(0)]],
                         device const uint *table [[buffer(1)]],
                         constant uint4& cfg [[buffer(2)]],
                         device uint *candidates [[buffer(3)]],
                         uint p [[thread_position_in_grid]]) {
    uint best=0;
    if (p && p+4<=cfg.x) {
        uint a=word4(src,p);
        uint stop=min(cfg.x-p,cfg.w);
        if (a==word4(src,p-1)) best=try_match(src,p,p-1,a,stop,best);
        uint base=(p>>10)*2048+key4(a);
        for (uint j=0;j<cfg.z && j<=p>>10 && (best>>21)<stop;++j)
            best=try_match(src,p,~table[base-j*2048],a,stop,best);
        if (p+8<=cfg.x && (best>>21)<stop) {
            base=cfg.y+(p>>15)*32768+key8(a,word4(src,p+4));
            for (uint j=0;j<cfg.z && j<=p>>15 && (best>>21)<stop;++j)
                best=try_match(src,p,~table[base-j*32768],a,stop,best);
        }
    }
    candidates[p]=best;
}
)metal";

struct Engine {
    id<MTLDevice> dev = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLComputePipelineState> build=nil, find=nil;
    id<MTLBuffer> table=nil, candidates=nil, shared=nil;
    std::mutex lock;
    Engine() {
        dev=MTLCreateSystemDefaultDevice();
        if (!dev || !dev.hasUnifiedMemory) return;
        NSError* error=nil;
        auto lib=[dev newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
        if (!lib) {
            return;
        }
        auto a=[lib newFunctionWithName:@"index_positions"];
        auto b=[lib newFunctionWithName:@"find_matches"];
        if (!a || !b) return;
        build=[dev newComputePipelineStateWithFunction:a error:&error];
        find=[dev newComputePipelineStateWithFunction:b error:&error];
        queue=[dev newCommandQueue];
    }
    bool run(const Bytes& bytes,int level,std::vector<ZSTD_Sequence>& seqs);
};

bool Engine::run(const Bytes& bytes,int level,std::vector<ZSTD_Sequence>& seqs) {
    if (!queue || !build || !find) return false;
    std::lock_guard<std::mutex> guard(lock);
    const uint32_t n=uint32_t(bytes.size());
    const uint32_t first=((n+1023)/1024)*2048, words=first+((n+32767)/32768)*32768;
    const uint32_t cfg[]={n,first,level<4?2u:6u,level<4?24u:48u};
    if (!table || table.length<words*4)
        table=[dev newBufferWithLength:words*4 options:MTLResourceStorageModePrivate];
    if (!shared || shared.length<n)
        shared=[dev newBufferWithLength:n options:MTLResourceStorageModeShared];
    if (!candidates || candidates.length<n*4)
        candidates=[dev newBufferWithLength:n*4 options:MTLResourceStorageModeShared];
    if (!shared || !table || !candidates) return false;
    std::memcpy(shared.contents,bytes.data(),n);
    auto cmd=[queue commandBuffer];
    auto clear=[cmd blitCommandEncoder];
    if (!clear) return false;
    [clear fillBuffer:table range:NSMakeRange(0,words*4) value:0];
    [clear endEncoding];
    for (int pass=0;pass<2;++pass) {
        auto pipeline=pass==0?build:find;
        auto enc=[cmd computeCommandEncoder];
        if (!enc) return false;
        [enc setComputePipelineState:pipeline];
        [enc setBuffer:shared offset:0 atIndex:0];
        [enc setBuffer:table offset:0 atIndex:1];
        [enc setBytes:cfg length:sizeof(cfg) atIndex:2];
        if (pass) [enc setBuffer:candidates offset:0 atIndex:3];
        auto width=std::min<NSUInteger>(pipeline.maxTotalThreadsPerThreadgroup,256);
        [enc dispatchThreads:MTLSizeMake(n,1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];
        [enc endEncoding];
    }
    [cmd commit];
    [cmd waitUntilCompleted];
    if (cmd.status!=MTLCommandBufferStatusCompleted) return false;
    // Keep disjoint sequences, skip weak matches before a longer one, and
    // extend long matches here to cap work at each speculative GPU position.
    auto hits=static_cast<const uint32_t*>(candidates.contents);
    uint32_t anchor=0;
    seqs.reserve(n/12);
    for (uint32_t i=1;i+4<=n;) {
        uint32_t len=hits[i]>>21, off=hits[i]&lowMask;
        if (!len) {++i;continue;}
        if (!off || off>i || len<4 || len>n-i) return false;
        if (len<cfg[3] && ((hits[i+1]>>21)>len+1 ||
            (level>=4 && (hits[i+2]>>21)>len+2))) {++i;continue;}
        uint32_t end=i+len;
        if (len==cfg[3]) while (end<n && bytes[end]==bytes[end-off]) ++end;
        while (i>anchor && i>off && bytes[i-1]==bytes[i-1-off]) --i;
        seqs.push_back({off,i-anchor,end-i,0});
        anchor=i=end;
    }
    return true;
}

bool encode(const Bytes& in,Bytes& out,int level) {
    static Engine gpu;
    std::vector<ZSTD_Sequence> seqs;
    if (!gpu.run(in,level,seqs)) return false;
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

bool metalZstd(const Bytes& input, Bytes& out, int level) {
    if (&input==&out || input.size()<262144 || input.size()>2097152 || level<1 || level>19)
        return false;
    @autoreleasepool {
        @try {
            try { return encode(input,out,level); } catch (...) { return false; }
        } @catch (NSException*) { return false; }
    }
}
