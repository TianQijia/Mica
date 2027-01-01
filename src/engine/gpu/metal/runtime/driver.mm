#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "driver.hpp"
#include <charconv>
#include <cstdlib>
#include <map>
#include <unordered_map>

namespace mica::gsc {
namespace {
// Compiled from the embedded Metal sources by the OS. The CLI is standalone
// on a machine with just the macOS runtime, including command-line-only Macs.
constexpr char source[] =
#include "gsc_metal.inc"
;
[[noreturn]] void failed(const char* operation, NSError* error) {
    throw Error(std::string("Metal ") + operation + ": " +
                (error ? error.localizedDescription.UTF8String : "unavailable"));
}
}

struct Context::Impl {
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLBuffer> indirect;
    U branch = 0, slot = 0;
    id<MTLLibrary> library;
    id<MTLCommandBuffer> commands;
    id<MTLComputeCommandEncoder> encoder;
    std::unordered_map<std::string, id<MTLComputePipelineState>> kernels;
    std::map<Device, id<MTLBuffer>> buffers;

    id<MTLComputePipelineState> pipeline(const char* name, U threads) {
        auto& p = kernels[name];
        if (!p) {
            NSError* error = nil;
            auto fn = [library newFunctionWithName:[NSString stringWithUTF8String:name]];
            if (!fn) failed(name, nil);
            auto descriptor = [MTLComputePipelineDescriptor new];
            descriptor.computeFunction = fn;
            descriptor.maxTotalThreadsPerThreadgroup = threads;
            descriptor.threadGroupSizeIsMultipleOfThreadExecutionWidth = !(threads % 32);
            p = [device newComputePipelineStateWithDescriptor:descriptor options:MTLPipelineOptionNone
                                                  reflection:nil error:&error];
            if (!p) failed(name, error);
            check(p.threadExecutionWidth == 32, "GSC1 requires 32-lane Metal SIMD groups");
        }
        return p;
    }

    void use(id<MTLBuffer> buffer) {
        [encoder useResource:buffer usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    }
    void begin() {
        // Serial dispatches order dependent accesses, including aliases
        // of the same buffer passed through different argument slots.
        if (encoder) return;
        commands = [queue commandBuffer];
        encoder = [commands computeCommandEncoder];
        check(encoder != nil, "Cannot create Metal command encoder");
        for (auto& item : buffers) use(item.second);
    }
    void finish() {
        if (!commands) return;
        check(!branch, "Readback inside a Metal dispatch plan");
        [encoder endEncoding];
        encoder = nil;
        auto batch = commands;
        commands = nil;
        [batch commit];
        [batch waitUntilCompleted];
        if (batch.status != MTLCommandBufferStatusCompleted) failed("command buffer", batch.error);
    }
    Byte* map(Device ptr, size_t bytes) {
        auto it = buffers.upper_bound(ptr);
        check(it != buffers.begin(), "Unknown Metal buffer");
        --it;
        const auto offset = ptr - it->first;
        auto buffer = it->second;
        check(offset <= buffer.length && bytes <= buffer.length - offset, "Invalid Metal buffer range");
        return static_cast<Byte*>(buffer.contents) + offset;
    }
};

Context::Context() : impl(std::make_unique<Impl>()) {}
Context::~Context() { discard(); }
void Context::synchronize() {
    @autoreleasepool { impl->finish(); }
}
void Context::discard() noexcept {
    // An interrupted batch must not hold buffers across an allocation retry.
    if (impl->encoder) [impl->encoder endEncoding];
    impl->encoder = nil;
    impl->commands = nil;
    endPaletteChoice();
}

std::string metalDeviceName() {
    @autoreleasepool {
        auto device=MTLCreateSystemDefaultDevice();
        if (!device || !device.hasUnifiedMemory || device.argumentBuffersSupport!=MTLArgumentBuffersTier2 ||
            ![device supportsFamily:MTLGPUFamilyApple7]) return {};
        return device.name.UTF8String;
    }
}

void Context::open() {
    @autoreleasepool {
        check(!impl->device, "Metal context already open");
        auto device = MTLCreateSystemDefaultDevice();
        if (!device || !device.hasUnifiedMemory || device.argumentBuffersSupport != MTLArgumentBuffersTier2 ||
            ![device supportsFamily:MTLGPUFamilyApple7])
            throw BackendUnavailable("GSC1 requires Apple silicon and compatible Metal");
        name = device.name.UTF8String;
        impl->device = device;
        impl->queue = [device newCommandQueue];
        check(impl->queue != nil, "Cannot create Metal command queue");
        limit = std::min<size_t>(device.recommendedMaxWorkingSetSize / 2,
                                 NSProcessInfo.processInfo.physicalMemory / 2);
        if (const char* s = std::getenv("MICA_METAL_MEMORY_MIB"); s && *s) {
            U mib = 0;
            const auto* end = s + std::strlen(s);
            const auto parsed = std::from_chars(s, end, mib);
            check(parsed.ec == std::errc{} && parsed.ptr == end && mib,
                  "MICA_METAL_MEMORY_MIB requires a positive integer");
            limit = std::min(limit, size_t(mib) << 20);
        }
        NSError* error = nil;
        impl->library = [device newLibraryWithSource:[NSString stringWithUTF8String:source]
                                              options:nil error:&error];
        if (!impl->library) failed("GSC1 library", error);
    }
}

void Context::dispatch(const char* kernel, U groups, U threads, const Wide* args, size_t bytes) {
    @autoreleasepool {
        auto pipeline = impl->pipeline(kernel, threads);
        check(threads <= pipeline.maxTotalThreadsPerThreadgroup, "Metal threadgroup too large");
        impl->begin();
        auto encoder = impl->encoder;
        [encoder setComputePipelineState:pipeline];
        [encoder setBytes:args length:bytes atIndex:0];
        MTLSize size = MTLSizeMake(threads, 1, 1);
        if (impl->branch) {
            const U slot = impl->slot++;
            check(slot < gsc_metal::dispatchCount && groups < (1u << 31), "Invalid Metal indirect grid");
            auto plan = impl->indirect;
            constexpr size_t offset = gsc_metal::paletteBytes;
            auto counts = static_cast<U*>(plan.contents) + offset / sizeof(U);
            counts[slot] = groups | ((impl->branch - 1) << 31);
            size_t grid = offset + gsc_metal::dispatchCount * sizeof(U) + slot * 3 * sizeof(U);
            [encoder dispatchThreadgroupsWithIndirectBuffer:plan indirectBufferOffset:grid
                                      threadsPerThreadgroup:size];
        } else {
            [encoder dispatchThreadgroups:MTLSizeMake(groups, 1, 1) threadsPerThreadgroup:size];
        }
    }
}

// A single command buffer for a complete image, including colour discovery.
// The CPU writes only the immutable grid sizes, before commit. The GPU
// selects a branch by zeroing unused indirect dispatches in a disjoint range.
void Context::beginPaletteChoice(Device palette) {
    impl->indirect = impl->buffers.at(palette);
    check(impl->indirect.length >= gsc_metal::paletteWorkspace, "Invalid Metal palette workspace");
    run("gsc_choose", 1, gsc_metal::dispatchCount, palette, palette + gsc_metal::paletteBytes);
    impl->branch = 1;
    impl->slot = 0;
}
void Context::indexedPath() { impl->branch = 2; }
void Context::endPaletteChoice() noexcept {
    impl->branch = 0;
    impl->indirect = nil;
}

Device Context::allocate(size_t bytes) {
    @autoreleasepool {
        if (bytes > impl->device.maxBufferLength) throw BudgetError("Metal buffer exceeds device limit");
        auto b = [impl->device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        check(b && b.gpuAddress && b.contents, "Metal allocation failed");
        impl->buffers.emplace(b.gpuAddress, b);
        if (impl->encoder) impl->use(b);
        return b.gpuAddress;
    }
}
void Context::release(Device ptr) noexcept { impl->buffers.erase(ptr); }
void Context::upload(Device dst, const void* src, size_t bytes) {
    if (!bytes) return;
    @autoreleasepool {
        impl->finish();
        std::memcpy(impl->map(dst, bytes), src, bytes);
    }
}
const Byte* Context::read(Device src, size_t bytes) {
    @autoreleasepool {
        impl->finish();
        return bytes ? impl->map(src, bytes) : nullptr;
    }
}
void Context::download(void* dst, Device src, size_t bytes) {
    if (bytes) std::memcpy(dst, read(src, bytes), bytes);
}
void Context::copy(Device dst, Device src, size_t bytes) {
    check(bytes <= UINT32_MAX, "Metal copy too large");
    run("gsc_copy", U((bytes + 4095) / 4096), 256, dst, src, bytes);
}
void Context::fill(Device dst, Byte value, size_t bytes) {
    check(bytes <= UINT32_MAX, "Metal fill too large");
    run("gsc_fill", U((bytes + 4095) / 4096), 256, dst, value, bytes);
}

Device Buffer::reserve(size_t bytes) {
    if (bytes <= capacity) return address;
    reset();
    if (bytes > ctx.limit - ctx.allocated) throw BudgetError("Metal memory budget exceeded");
    const auto size = std::min((bytes + 65535) & ~size_t(65535), ctx.limit - ctx.allocated);
    address = ctx.allocate(size);
    capacity = size;
    ctx.allocated += size;
    ctx.peak = std::max(ctx.peak, ctx.allocated);
    return address;
}
void Buffer::reset() noexcept {
    if (address) {
        ctx.release(address);
        ctx.allocated -= capacity;
        address = capacity = 0;
    }
}

View HostBuffer::read(Buffer& buffer, size_t n, Device flag, U* result) {
    if (flag) ctx.download(result, flag, sizeof(U));
    current = {ctx.read(buffer.data(), n), n};
    held.swap(buffer);
    return current;
}
Device HostBuffer::upload(Buffer& staging, const Byte* data, size_t length) {
    if (current.data == data && length <= current.size) return held.data();
    ctx.upload(staging.reserve(length), data, length);
    return staging.data();
}
}
