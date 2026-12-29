// Metal only participates in encoding. No FP value, iterative state or
// training image is needed by the decoder. The GPU returns quantized Q10.
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#include "learn.hpp"
#include <cstdio>
#include <cstring>
#include <mutex>
namespace shlearn {
namespace {
constexpr int chunk=128;
struct Job {uint32_t first,n,model;};
struct Span {uint32_t start,count;};
std::mutex gate;
id<MTLDevice> device;
id<MTLCommandQueue> queue;
id<MTLComputePipelineState> reducePSO,solvePSO;
const char src[]=R"METAL(
#include <metal_stdlib>
using namespace metal;
struct Row {short x[16]; short target, activity;};
struct Job {uint first,n,model;};
// One workgroup forms the normal equations X'WX and X'Wy from 128 rows.
// The order is fixed. No floating point atomics, no cross-group races.
kernel void accumulate_fit(const device Row* data [[buffer(0)]],
                           const device Job* jobs [[buffer(1)]],
                           const device short* params [[buffer(2)]],
                           device float* sums [[buffer(3)]],
                           constant uint& pass [[buffer(4)]],
                           uint tid [[thread_index_in_threadgroup]],
                           uint group [[threadgroup_position_in_grid]]) {
    threadgroup float x[128][17];
    threadgroup float wt[128];
    const Job job=jobs[group];
    if(tid<job.n){
        const device Row& a=data[job.first+tid];
        float e=float(a.target);
        for(uint i=0;i<16;++i){
            const float z=float(a.x[i]);
            x[tid][i]=z;
            if(pass)e-=z*(float(params[job.model*16+i])/1024.0f);
        }
        x[tid][16]=float(a.target);
        wt[tid]=pass ? 1.0f/(0.5f+abs(e)) : 1.0f/(1.0f+0.05f*a.activity);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    const uint a=tid/17,b=tid%17;
    float v=0;
    if(b>=a){
        for(uint j=0;j<job.n;++j)
            v+=x[j][a]*wt[j]*x[j][b];
        sums[group*272+tid]=v;
    }
}
// One SIMD group solves a regularized regression per context. Lane r owns
// row r. All lanes take every broadcast, including the unused upper half.
kernel void solve_fit(const device float* sums [[buffer(0)]],
                      const device uint2* spans [[buffer(1)]],
                      device short* coeff [[buffer(2)]],
                      uint lane [[thread_index_in_threadgroup]],
                      uint group [[threadgroup_position_in_grid]]) {
    const uint2 range=spans[group];
    const uint r=lane&15;
    float row[17];
    for(uint c=0;c<17;c++){
        float s=r==c ? 64.0f : 0.0f;
        const uint at=min(r,c)*17+max(r,c);
        for(uint t=0;t<range.y;++t)s+=sums[(range.x+t)*272+at];
        row[c]=s;
    }
    for(ushort pivot=0;pivot<16;pivot++){
        float k=row[pivot];
        const float div=max(1.0f,simd_broadcast(k,pivot));
        for(uint c=0;c<17;c++){
            const float val=simd_broadcast(row[c],pivot)/div;
            row[c]=r==pivot ? val : row[c]-k*val;
        }
    }
    if(lane<16)coeff[group*16+lane]=short(rint(clamp(row[16]*1024.0f,-3072.0f,3072.0f)));
}
)METAL";
bool ready(){
    if(queue && reducePSO && solvePSO)return true;
    device=MTLCreateSystemDefaultDevice();
    if(!device)return false;
    queue=[device newCommandQueue]; NSError *err=nil;
    id<MTLLibrary> library=[device newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&err];
    if(!library){std::fprintf(stderr,"Metal training: %s\n",err.localizedDescription.UTF8String);return false;}
    reducePSO=[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"accumulate_fit"] error:&err];
    solvePSO=[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"solve_fit"] error:&err];
    if(!reducePSO||!solvePSO||reducePSO.maxTotalThreadsPerThreadgroup<272||solvePSO.threadExecutionWidth!=32){
        reducePSO=nil; solvePSO=nil;return false;
    }
    return queue!=nil;
}
}
int fit(const Bins& data,Weight* result,int rounds,double& gpuMS){
    std::lock_guard<std::mutex> lock(gate);
    @autoreleasepool {
        if(!ready()||!result||rounds<1)return 1;
        std::vector<Job> jobs;
        Span spans[contexts];unsigned total=0;
        for(unsigned i=0;i<contexts;i++){
            const unsigned count=unsigned(data[i].size());
            spans[i]={unsigned(jobs.size()),(count+chunk-1)/chunk};
            for(unsigned k=0;k<count;k+=chunk)
                jobs.push_back({total+k,std::min(unsigned(chunk),count-k),i});
            total+=count;
        }
        if(total==0 || total>2000000)return 2;
        const auto shared=MTLResourceStorageModeShared;
        id<MTLBuffer> rows=[device newBufferWithLength:total*sizeof(Row) options:shared];
        id<MTLBuffer> ranges=[device newBufferWithBytes:spans length:sizeof(spans) options:shared];
        id<MTLBuffer> tasks=[device newBufferWithBytes:jobs.data() length:sizeof(Job)*jobs.size() options:shared];
        id<MTLBuffer> table=[device newBufferWithLength:contexts*sizeof(Weight) options:shared];
        id<MTLBuffer> sums=[device newBufferWithLength:jobs.size()*272*sizeof(float) options:MTLResourceStorageModePrivate];
        if(!rows||!ranges||!tasks||!table||!sums)return 3;
        auto* dst=static_cast<Row*>(rows.contents);
        for(auto& bin:data)if(!bin.empty()){
            std::memcpy(dst,bin.data(),bin.size()*sizeof(Row));dst+=bin.size();
        }
        id<MTLCommandBuffer> cmd=[queue commandBuffer];
        if(!cmd)return 4;
        for(unsigned pass=0;pass<unsigned(rounds);pass++){
            id<MTLComputeCommandEncoder> c=[cmd computeCommandEncoder];
            if(!c)return 5;
            [c setComputePipelineState:reducePSO];
            [c setBuffer:rows offset:0 atIndex:0];[c setBuffer:tasks offset:0 atIndex:1];
            [c setBuffer:table offset:0 atIndex:2];[c setBuffer:sums offset:0 atIndex:3];
            [c setBytes:&pass length:sizeof(pass) atIndex:4];
            [c dispatchThreadgroups:MTLSizeMake(jobs.size(),1,1) threadsPerThreadgroup:MTLSizeMake(272,1,1)];
            [c endEncoding];
            c=[cmd computeCommandEncoder];if(!c)return 6;
            [c setComputePipelineState:solvePSO];
            [c setBuffer:sums offset:0 atIndex:0];[c setBuffer:ranges offset:0 atIndex:1];
            [c setBuffer:table offset:0 atIndex:2];
            [c dispatchThreadgroups:MTLSizeMake(contexts,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
            [c endEncoding];
        }
        [cmd commit];[cmd waitUntilCompleted];
        if(cmd.status!=MTLCommandBufferStatusCompleted)return 7;
        gpuMS=1000.*(cmd.GPUEndTime-cmd.GPUStartTime);
        std::memcpy(result,table.contents,contexts*sizeof(Weight));return 0;
    }
}
}
