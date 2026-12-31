#include "../common/gpu_zstd.hpp"
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#include <algorithm>
#include <cstring>
#include <mutex>

namespace shp::zstdgpu {
namespace {
// Separate 4-byte / 8-byte indexes. Atomic max on inverted positions keeps
// the earliest candidate in each shard, independent of thread scheduling.
constexpr const char source[]=R"metal(
#include <metal_stdlib>
using namespace metal;
typedef device const uchar* Source;
typedef device atomic_uint* Slots;
typedef device const uint* Table;
inline uint word4(Source s,uint p) {
    return uint(s[p]) | (uint(s[p+1])<<8) | (uint(s[p+2])<<16) | (uint(s[p+3])<<24);
}
inline uint byteAt(Source s,uint p) { return uint(s[p]); }
inline void keepMax(Slots slots,uint i,uint value) {
    atomic_fetch_max_explicit(slots+i,value,memory_order_relaxed);
}
)metal"
#include "gpu_zstd_match_string.inc"
R"metal(
kernel void index_positions(device const uchar *src [[buffer(0)]],
                            device atomic_uint *index [[buffer(1)]],
                            constant uint4& cfg [[buffer(2)]],
                            uint p [[thread_position_in_grid]]) {
    indexPosition(src,index,cfg,p);
}
kernel void find_matches(device const uchar *src [[buffer(0)]],
                         device const uint *table [[buffer(1)]],
                         constant uint4& cfg [[buffer(2)]],
                         device uint *candidates [[buffer(3)]],
                         uint p [[thread_position_in_grid]]) {
    candidates[p]=bestMatch(src,table,cfg,p);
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
    bool run(const Bytes& bytes,const Config& cfg,const Visitor& visit);
};

bool Engine::run(const Bytes& bytes,const Config& cfg,const Visitor& visit) {
    if (!queue || !build || !find) return false;
    std::lock_guard<std::mutex> guard(lock);
    const auto n=cfg.n,words=cfg.words();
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
        [enc setBytes:&cfg length:sizeof(cfg) atIndex:2];
        if (pass) [enc setBuffer:candidates offset:0 atIndex:3];
        auto width=std::min<NSUInteger>(pipeline.maxTotalThreadsPerThreadgroup,256);
        [enc dispatchThreads:MTLSizeMake(n,1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];
        [enc endEncoding];
    }
    [cmd commit];
    [cmd waitUntilCompleted];
    if (cmd.status!=MTLCommandBufferStatusCompleted) return false;
    return visit(static_cast<const uint32_t*>(candidates.contents));
}
}

bool matches(const Bytes& input,const Config& cfg,const Visitor& visit) {
    @autoreleasepool {
        @try {
            static Engine gpu;
            return gpu.run(input,cfg,visit);
        } @catch (NSException*) { return false; }
    }
}
}
