// CXM1 batched logits for both encoding and decoding. Compile with -fobjc-arc
// and link Metal and Foundation. All model arithmetic stays in signed integers.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "../common/gpu_model.hpp"
#include <cstring>
#include <mutex>
#include <cstdio>

namespace shpyr {
namespace {
const char source[] = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Hidden { short4 w[48][16]; int4 bias[16]; };
struct Output { short2 w[48][16]; int2 bias[16]; };
struct Model { Hidden a,b; Output c; };

inline int3 hidden(int3 x, const device Hidden& layer, uint lane, ushort first) {
    int3 s=layer.bias[lane].xyz;
    #pragma clang loop unroll(full)
    for (ushort j=0; j<16; ++j) {
        ushort k=first+j;
        s+=int3(layer.w[j][lane].xyz)*simd_shuffle(x.x,k);
        s+=int3(layer.w[j+16][lane].xyz)*simd_shuffle(x.y,k);
        s+=int3(layer.w[j+32][lane].xyz)*simd_shuffle(x.z,k);
    }
    return s;
}
kernel void cxm(const device char* features [[buffer(0)]],
                const device Model& net [[buffer(1)]],
                device short* logits [[buffer(2)]],
                uint gid [[thread_position_in_grid]],
                ushort simdLane [[thread_index_in_simdgroup]]) {
    uint row=gid>>4, lane=gid&15;
    ushort first=simdLane&16;
    uint base=row*48+lane;
    int3 x=int3(features[base],features[base+16],features[base+32]);
    x=clamp((hidden(x,net.a,lane,first)+256)>>9,0,4096);
    x=clamp((hidden(x,net.b,lane,first)+512)>>10,0,4096);
    int2 s=net.c.bias[lane];
    #pragma clang loop unroll(full)
    for (ushort j=0;j<16;++j) {
        ushort k=first+j;
        s+=int2(net.c.w[j][lane])*simd_shuffle(x.x,k);
        s+=int2(net.c.w[j+16][lane])*simd_shuffle(x.y,k);
        s+=int2(net.c.w[j+32][lane])*simd_shuffle(x.z,k);
    }
    short2 q=short2(clamp((s+1024)>>11,-16000,16000));
    logits[row*32+lane]=q.x;
    logits[row*32+lane+16]=q.y;
}
)MSL";

std::mutex gate;
id<MTLDevice> gpu;
id<MTLCommandQueue> queue;
id<MTLComputePipelineState> pipeline;
id<MTLBuffer> weights, input, output;
NSUInteger capacity=0;
NSUInteger groupThreads=0;

int setup() {
    if(pipeline) return 0;
    gpu=MTLCreateSystemDefaultDevice();
    if(!gpu) return 3;
    queue=[gpu newCommandQueue];
    if(!queue) return 4;
    NSError *error=nil;
    id<MTLLibrary> lib=[gpu newLibraryWithSource:[NSString stringWithUTF8String:source]
                                       options:nil error:&error];
    if(!lib) {
        std::fprintf(stderr,"Metal CXM kernel: %s\n",error.localizedDescription.UTF8String);
        return 5;
    }
    id<MTLFunction> fn=[lib newFunctionWithName:@"cxm"];
    if(!fn) return 6;
    id<MTLComputePipelineState> result=[gpu newComputePipelineStateWithFunction:fn error:&error];
    if(!result) {
        std::fprintf(stderr,"Metal CXM pipeline: %s\n",error.localizedDescription.UTF8String);
        return 7;
    }
    if(result.threadExecutionWidth!=32 || result.maxTotalThreadsPerThreadgroup<32) return 8;
    groupThreads=MIN((NSUInteger)128,result.maxTotalThreadsPerThreadgroup)&~NSUInteger(31);
    pipeline=result;
    return 0;
}
}

int init(const Model& params) {
    std::lock_guard<std::mutex> guard(gate);
    @autoreleasepool {
        weights=nil;
        int status=setup();
        if(status) return status;
        weights=[gpu newBufferWithBytes:&params length:sizeof(params) options:MTLResourceStorageModeShared];
        return weights ? 0 : 9;
    }
}

int eval(const int8_t* features,int16_t* logits,int n) {
    if(n<0 || n>(1<<24) || (n && (!features||!logits))) return 1;
    if(n==0) return 0;
    std::lock_guard<std::mutex> guard(gate);
    @autoreleasepool {
        if(!weights) return 2;
        NSUInteger count=NSUInteger(n);
        if(count>capacity) {
            NSUInteger next=1024;
            while(next<count) next*=2;
            if(next*outputs*sizeof(int16_t)>gpu.maxBufferLength) return 9;
            id<MTLBuffer> a=[gpu newBufferWithLength:next*inputs options:MTLResourceStorageModeShared];
            id<MTLBuffer> b=[gpu newBufferWithLength:next*outputs*sizeof(int16_t) options:MTLResourceStorageModeShared];
            if(!a || !b) return 9;
            input=a;output=b;capacity=next;
        }
        std::memcpy(input.contents,features,count*inputs);
        id<MTLCommandBuffer> cmd=[queue commandBuffer];
        id<MTLComputeCommandEncoder> compute=[cmd computeCommandEncoder];
        if(!cmd || !compute) return 10;
        [compute setComputePipelineState:pipeline];
        [compute setBuffer:input offset:0 atIndex:0];
        [compute setBuffer:weights offset:0 atIndex:1];
        [compute setBuffer:output offset:0 atIndex:2];
        [compute dispatchThreads:MTLSizeMake(count*lanes,1,1)
             threadsPerThreadgroup:MTLSizeMake(groupThreads,1,1)];
        [compute endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if(cmd.status!=MTLCommandBufferStatusCompleted) return 11;
        std::memcpy(logits,output.contents,count*outputs*sizeof(int16_t));
        return 0;
    }
}
}
