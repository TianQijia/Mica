#pragma once
// Minimal Windows x64 CUDA Driver API bindings. Loading is explicit so
// the existing SHC, SHPACK1 and D3D11 paths need no CUDA installation.
#include <windows.h>
#include "../../common/runtime/types.hpp"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mica::gsc {
using Handle = void*;
class Driver {
    HMODULE library;
    template<typename Fn> Fn load(const char* name) {
        auto address = GetProcAddress(library, name);
        if (!address) throw Error(std::string("CUDA driver entry point unavailable: ") + name);
        return reinterpret_cast<Fn>(address);
    }
public:
    Driver() : library(LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        check(library != nullptr, "NVIDIA CUDA driver unavailable (nvcuda.dll)");
    }
    ~Driver() { if (library) FreeLibrary(library); }
    Driver(const Driver&) = delete;
    Driver& operator=(const Driver&) = delete;
    template<typename... Args>
    using Fn = int (WINAPI *)(Args...);
    // Initialize the exports only after LoadLibraryExW has succeeded.
    struct Api {
        Fn<U> init;
        Fn<int*> version, count;
        Fn<int*, int> get;
        Fn<char*, int, int> name;
        Fn<int*, int*, int> capability;
        Fn<Handle*, U, int> create;
        Fn<Handle> destroy;
        Fn<> sync;
        Fn<Handle*, const void*> module;
        Fn<Handle> unload;
        Fn<Handle*, Handle, const char*> function;
        Fn<Handle, U, U, U, U, U, U, U, Handle, void**, void**> launch;
        Fn<Device*, size_t> alloc;
        Fn<Device> release;
        Fn<Device, const void*, size_t> upload;
        Fn<void*, Device, size_t> download;
        Fn<Device, Device, size_t> copy;
        Fn<Device, Byte, size_t> memset;
        Fn<size_t*, size_t*> memory;
        Fn<int, const char**> error;
        Fn<void**, size_t> hostAlloc;
        Fn<void*> hostFree;
        Fn<void*, Device, size_t, Handle> downloadAsync;
        Fn<Device, const void*, size_t, Handle> uploadAsync;
    };
    Api bind() {
#define MICA_DRIVER(member, name) load<decltype(Api::member)>(name)
        return {
            MICA_DRIVER(init, "cuInit"), MICA_DRIVER(version, "cuDriverGetVersion"),
            MICA_DRIVER(count, "cuDeviceGetCount"), MICA_DRIVER(get, "cuDeviceGet"),
            MICA_DRIVER(name, "cuDeviceGetName"), MICA_DRIVER(capability, "cuDeviceComputeCapability"),
            MICA_DRIVER(create, "cuCtxCreate_v2"), MICA_DRIVER(destroy, "cuCtxDestroy_v2"),
            MICA_DRIVER(sync, "cuCtxSynchronize"), MICA_DRIVER(module, "cuModuleLoadData"),
            MICA_DRIVER(unload, "cuModuleUnload"), MICA_DRIVER(function, "cuModuleGetFunction"),
            MICA_DRIVER(launch, "cuLaunchKernel"), MICA_DRIVER(alloc, "cuMemAlloc_v2"),
            MICA_DRIVER(release, "cuMemFree_v2"), MICA_DRIVER(upload, "cuMemcpyHtoD_v2"),
            MICA_DRIVER(download, "cuMemcpyDtoH_v2"), MICA_DRIVER(copy, "cuMemcpyDtoD_v2"),
            MICA_DRIVER(memset, "cuMemsetD8_v2"), MICA_DRIVER(memory, "cuMemGetInfo_v2"),
            MICA_DRIVER(error, "cuGetErrorString"), MICA_DRIVER(hostAlloc, "cuMemAllocHost_v2"),
            MICA_DRIVER(hostFree, "cuMemFreeHost"),
            MICA_DRIVER(downloadAsync, "cuMemcpyDtoHAsync_v2"),
            MICA_DRIVER(uploadAsync, "cuMemcpyHtoDAsync_v2")
        };
#undef MICA_DRIVER
    }
};

struct Card {
    int ordinal, device, major, minor;
    std::string name;
    int sm() const { return major * 10 + minor; }
    bool supported() const { return sm() >= 75; }
    int binary() const {
        // Generic CUBINs can run on later minor versions in the same family.
        for (int target = sm(); target >= major * 10; --target)
            if (FindResourceW(nullptr, MAKEINTRESOURCEW(400 + target), RT_RCDATA)) return target;
        return 0;
    }
};

class Context {
    Driver driver;
    Handle context = nullptr, module = nullptr;
    std::unordered_map<std::string, Handle> kernels;
    const void* resource(int id) {
        auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
        check(res && SizeofResource(nullptr, res), "Missing embedded CUDA code");
        auto data = LockResource(LoadResource(nullptr, res));
        check(data != nullptr, "Cannot load embedded CUDA code");
        return data;
    }
    void cleanup() noexcept {
        if (module) api.unload(module);
        if (context) api.destroy(context);
    }
public:
    static constexpr size_t rasterBatch = 1;
    static constexpr U historyThreads = 32;
    static constexpr U candidatesPerGroup = 1;
    static constexpr U histogramCopies = 1;
    static constexpr U lookupWords(U, U tokens) { return tokens / 2; }
    static constexpr U paletteLookup = 40960;
    static constexpr U paletteProbe = 256;
    static constexpr U paletteWorkspace = 8192;
    static std::pair<U, U> predictionGrid(U count, U) { return {count * 32, count * 128}; }
    Driver::Api api = driver.bind();
    std::vector<Card> cards;
    int version = 0;
    int selected = -1;
    int native = 0, ptx = 0;
    size_t totalBytes = 0;
    size_t allocated = 0;
    size_t peak = 0;
    size_t limit = 0;
    void call(int rc, const char* what) const {
        if (!rc) return;
        const char* reason = nullptr;
        api.error(rc, &reason);
        throw Error(std::string("CUDA ") + what + " (" + std::to_string(rc) + ") " +
                    (reason ? reason : "unknown error"));
    }
    Context() {
        static_assert(sizeof(void*) == 8);
        call(api.init(0), "init");
        call(api.version(&version), "driver version");
        int count = 0;
        call(api.count(&count), "device count");
        for (int i = 0; i < count; ++i) {
            Card card{i, 0, 0, 0, {}};
            char name[256]{};
            call(api.get(&card.device, i), "device");
            call(api.name(name, sizeof(name), card.device), "device name");
            call(api.capability(&card.major, &card.minor, card.device), "compute capability");
            card.name = name;
            cards.push_back(card);
        }
    }
    ~Context() { cleanup(); }
    void open() {
        check(context == nullptr, "CUDA context already open");
        if (const auto* target = std::getenv("MICA_GPU")) {
            check(!*target || !_stricmp(target, "auto") || !_stricmp(target, "nvidia"),
                  "CUDA requires MICA_GPU=nvidia or auto. Use MICA_CUDA_DEVICE for a CUDA ordinal.");
        }
        const auto* ord = std::getenv("MICA_CUDA_DEVICE");
        for (const auto& card : cards) {
            if (card.supported() && (!ord || !*ord || std::to_string(card.ordinal) == ord)) {
                selected = card.ordinal;
                break;
            }
        }
        check(selected >= 0, "No matching NVIDIA CUDA device with compute capability 7.5 or later");
        const auto& card = cards[selected];
        call(api.create(&context, 0, card.device), "context creation");
        const char* request = std::getenv("MICA_CUDA_CODE");
        const std::string code = request && *request ? request : "auto";
        check(code=="auto" || code=="ptx", "MICA_CUDA_CODE accepts auto or ptx");
        native = code == "auto" ? card.binary() : 0;
        if (native) {
            auto rc = api.module(&module, resource(400 + native));
            if (rc == 200 || rc == 209) native = 0; // Invalid image or no compatible binary.
            else call(rc, "native kernel load (check NVIDIA driver version)");
        }
        if (!native) {
            ptx = 75;
            call(api.module(&module, resource(301)),
                 "PTX 8.8 load (check NVIDIA driver version)");
        }
        size_t free = 0;
        call(api.memory(&free, &totalBytes), "memory information");
        limit = std::min(free * 3 / 4, totalBytes / 2);
        if (const char* s = std::getenv("MICA_CUDA_MEMORY_MIB"); s && *s) {
            U mib = 0;
            const auto* end = s + std::strlen(s);
            const auto parsed = std::from_chars(s, end, mib);
            check(parsed.ec == std::errc{} && parsed.ptr == end && mib,
                  "MICA_CUDA_MEMORY_MIB requires a positive integer");
            limit = std::min(limit, size_t(mib) << 20);
        }
    }
    template<typename... Args> void run(const char* name, U grid, U threads, Args... args) {
        if (!grid) return;
        auto& kernel = kernels[name];
        if (!kernel) call(api.function(&kernel, module, name), name);
        void* params[] = {static_cast<void*>(&args)...};
        call(api.launch(kernel, grid, 1, 1, threads, 1, 1, 0, nullptr, params, nullptr), name);
    }
    void upload(Device dst, const void* src, size_t bytes) {
        if (bytes) call(api.upload(dst, src, bytes), "host-to-device transfer");
    }
    void download(void* dst, Device src, size_t bytes) {
        if (bytes) call(api.download(dst, src, bytes), "device-to-host transfer");
    }
    void copy(Device dst, Device src, size_t bytes) {
        if (bytes) call(api.copy(dst, src, bytes), "device copy");
    }
    void fill(Device dst, Byte value, size_t bytes) {
        if (bytes) call(api.memset(dst, value, bytes), "fill buffer");
    }
    void zero(Device dst, size_t bytes) { fill(dst, 0, bytes); }
};

class Buffer {
    Context& ctx;
    Device ptr = 0;
    size_t capacity = 0;
public:
    explicit Buffer(Context& device) : ctx(device) {}
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { reset(); }
    void reset() noexcept {
        if (ptr) {
            ctx.api.release(ptr);
            ctx.allocated -= capacity;
            capacity = 0;
            ptr = 0;
        }
    }
    Device reserve(size_t bytes) {
        if (capacity >= bytes) return ptr;
        reset();
        if (bytes > ctx.limit - ctx.allocated) throw BudgetError("CUDA memory budget exceeded");
        // Round to pages for reuse across successively larger images.
        const size_t rounded = (bytes + 65535) & ~size_t(65535);
        size_t size = std::min(rounded, ctx.limit - ctx.allocated);
        Device next = 0;
        ctx.call(ctx.api.alloc(&next, size), "device allocation");
        ptr = next;
        capacity = size;
        ctx.allocated += size;
        ctx.peak = std::max(ctx.allocated, ctx.peak);
        return ptr;
    }
    Device data() const { return ptr; }
};

class HostBuffer {
    Context& ctx;
    Byte* pinned = nullptr;
    size_t reserved = 0;
    Bytes pageable;
public:
    void reset() noexcept;
    explicit HostBuffer(Context& context) : ctx(context) {}
    HostBuffer(const HostBuffer&) = delete;
    HostBuffer& operator=(const HostBuffer&) = delete;
    ~HostBuffer() { reset(); }
    bool owns(const Byte* p, size_t n) const { return pinned && p == pinned && n <= reserved; }
    Device upload(Buffer& staging, const Byte* data, size_t length) {
        auto in = staging.reserve(length);
        if (owns(data, length))
            ctx.call(ctx.api.uploadAsync(in,data,length,nullptr), "upload pinned packet");
        else ctx.upload(in, data, length);
        return in;
    }
    View read(Buffer& buffer, size_t n, Device flag = 0, U* result = nullptr);
};

inline void HostBuffer::reset() noexcept {
    if (pinned) ctx.api.hostFree(pinned);
    pinned = nullptr;
    reserved = 0;
}

inline View HostBuffer::read(Buffer& buffer, size_t n, Device flag, U* result) {
    Device src = buffer.data();
    if (!n) {
        if (flag) ctx.download(result,flag,sizeof(U));
        return {nullptr,0};
    }
    // Bound locked memory even for very large valid inputs. In low-memory
    // conditions ordinary host RAM still supports the same GPU data path.
    constexpr size_t limit = 128u << 20;
    if (n > reserved && n <= limit) {
        reset();
        size_t next = 64u << 10;
        while (next < n) next *= 2;
        void* p = nullptr;
        int rc = ctx.api.hostAlloc(&p, next + sizeof(U));
        if (rc && rc != 2) ctx.call(rc, "page-locked host allocation");
        if (!rc) {
            pinned = static_cast<Byte*>(p);
            reserved = next;
        }
    }
    if (n <= reserved) {
        if (!pageable.empty()) Bytes().swap(pageable);
        // Enqueue the status copy on the same stream as the synchronous
        // data copy. Expose the view only after both are complete.
        if (flag) ctx.call(ctx.api.downloadAsync(pinned+reserved,flag,sizeof(U),nullptr),
                           "readback status");
        ctx.download(pinned,src,n);
        if (flag) std::memcpy(result,pinned+reserved,sizeof(U));
        return {pinned,n};
    }
    reset();
    pageable.resize(n);
    if (flag) ctx.download(result,flag,sizeof(U));
    ctx.download(pageable.data(),src,n);
    return {pageable.data(),n};
}

}
