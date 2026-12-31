#include "../common/gpu.hpp"
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <unistd.h>

namespace shp {
namespace {
constexpr const char shader[] = R"metal(
#include <metal_stdlib>
using namespace metal;
kernel void shp_delta(device const uchar *rgb [[buffer(0)]],
                      device const uchar *pred [[buffer(1)]],
                      device uchar *out [[buffer(2)]],
                      device atomic_uint *changed [[buffer(3)]],
                      constant uint &count [[buffer(4)]],
                      uint tid [[thread_position_in_grid]]) {
    uint i = tid * 4;
    bool diff = false;
    if (i+4 <= count) {
        uchar4 a = ((device const uchar4*)rgb)[tid];
        uchar4 b = ((device const uchar4*)pred)[tid];
        uchar4 d = uchar4(uint4(a) - uint4(b));
        ((device uchar4*)out)[tid] = d;
        diff = any(d != uchar4(0));
    } else {
        for (; i < count; ++i) {
            uchar d = uchar(uint(rgb[i]) - uint(pred[i]));
            out[i] = d;
            diff |= d != 0;
        }
    }
    // One write per nonempty SIMD group, independent of completion order.
    if (simd_any(diff) && simd_is_first())
        atomic_store_explicit(changed, 1u, memory_order_relaxed);
}
)metal";

struct Backend {
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLComputePipelineState> pipeline = nil;
    id<MTLBuffer> flag = nil, output = nil;
    std::string name;
    std::mutex gate;
    const size_t page = size_t(getpagesize());

    Backend() {
        device = MTLCreateSystemDefaultDevice();
        if (!device || !device.hasUnifiedMemory) return;
        NSError* error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithUTF8String:shader]
                                                     options:nil error:&error];
        if (!library) return;
        id<MTLFunction> function = [library newFunctionWithName:@"shp_delta"];
        if (!function) return;
        pipeline = [device newComputePipelineStateWithFunction:function error:&error];
        queue = [device newCommandQueue];
        flag = [device newBufferWithLength:sizeof(uint32_t) options:MTLResourceStorageModeShared];
        if (!pipeline || !queue || !flag || !device.name.UTF8String) return;
        name = device.name.UTF8String;
    }
    id<MTLBuffer> input(const uint8_t* src, size_t n) {
        // Only wrap complete, page-aligned ranges owned by the caller through
        // waitUntilCompleted. Never read outside the vector's logical size.
        if (uintptr_t(src)%page==0 && n%page==0) {
            id<MTLBuffer> view = [device newBufferWithBytesNoCopy:const_cast<uint8_t*>(src)
                                      length:n options:MTLResourceStorageModeShared deallocator:nil];
            if (view) return view;
        }
        return [device newBufferWithBytes:src length:n options:MTLResourceStorageModeShared];
    }
    bool run(const Bytes& rgb, Bytes& pred, bool& changed) {
        if (name.empty() || rgb.size()>device.maxBufferLength) return false;
        std::lock_guard<std::mutex> lock(gate);
        const size_t n=rgb.size();
        if (!output || output.length<n) {
            output=[device newBufferWithLength:n options:MTLResourceStorageModeShared];
            if (!output) return false;
        }
        auto* status=static_cast<uint32_t*>(flag.contents);
        *status=0;
        id<MTLCommandBuffer> cmd=[queue commandBuffer];
        id<MTLComputeCommandEncoder> encoder=[cmd computeCommandEncoder];
        if (!encoder) return false;
        [encoder setComputePipelineState:pipeline];
        [encoder setBuffer:flag offset:0 atIndex:3];
        // One command buffer and one CPU/GPU synchronization. For page-aligned
        // large allocations only the final partial page needs a staging copy.
        const size_t aligned=(uintptr_t(rgb.data())%page==0 &&
                              uintptr_t(pred.data())%page==0) ? n-n%page : 0;
        for (size_t start=0; start<n;) {
            uint32_t len=uint32_t(start==0 && aligned ? aligned : n-start);
            auto a=input(rgb.data()+start, len), b=input(pred.data()+start, len);
            if (!a || !b) { [encoder endEncoding]; return false; }
            [encoder setBuffer:a offset:0 atIndex:0];
            [encoder setBuffer:b offset:0 atIndex:1];
            [encoder setBuffer:output offset:start atIndex:2];
            [encoder setBytes:&len length:sizeof(len) atIndex:4];
            const NSUInteger tg=std::min<NSUInteger>(256,pipeline.maxTotalThreadsPerThreadgroup);
            [encoder dispatchThreads:MTLSizeMake((len+3u)/4u,1,1)
                threadsPerThreadgroup:MTLSizeMake(tg,1,1)];
            start+=len;
        }
        [encoder endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status!=MTLCommandBufferStatusCompleted) return false;
        // The destination is untouched until both dispatches succeed.
        if (*status) std::memcpy(pred.data(),output.contents,n);
        else std::memset(pred.data(),0,n);
        changed=*status!=0;
        return true;
    }
};
Backend& backend() {
    static Backend instance;
    return instance;
}
}

const char* gpuDevice() {
    @autoreleasepool {
        @try {
            try { return backend().name.c_str(); }
            catch (...) { return ""; }
        } @catch (NSException*) { return ""; }
    }
}
bool gpuDelta(const Bytes& rgb, Bytes& prediction, bool& changed) {
    if (rgb.size()!=prediction.size() || rgb.empty() || &rgb==&prediction ||
        rgb.size()>UINT32_MAX-4u) return false;
    @autoreleasepool {
        @try {
            try { return backend().run(rgb,prediction,changed); }
            catch (...) { return false; }
        } @catch (NSException*) { return false; }
    }
}
}
