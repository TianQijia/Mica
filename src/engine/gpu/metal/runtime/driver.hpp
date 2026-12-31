#pragma once
#include "../../common/runtime/types.hpp"
#include <memory>
#include "limits.hpp"

namespace mica::gsc {
// Device is a Metal GPU address. Offsets are in bytes, including unaligned
// PNG chunks. The host only maps shared memory at an explicit transfer.
class Context {
    struct Impl;
    std::unique_ptr<Impl> impl;
    void dispatch(const char* name, U groups, U threads, const Wide* args, size_t bytes);
    Device allocate(size_t bytes);
    void release(Device address) noexcept;
    const Byte* read(Device address, size_t bytes);
    friend class Buffer;
    friend class HostBuffer;
public:
    static constexpr size_t rasterBatch = 32;
    static constexpr U historyThreads = 256;
    static constexpr U candidatesPerGroup = 32;
    static constexpr U histogramCopies = gsc_metal::histogramCopies;
    static constexpr U lookupWords(U states, U tokens) {
        return states / gsc_metal::lookupWidth + tokens * gsc_metal::lookupWidth;
    }
    static constexpr U paletteLookup = 8 * 4096 * sizeof(U);
    static constexpr U paletteProbe = 1024;
    static constexpr U paletteWorkspace = gsc_metal::paletteWorkspace;
    static std::pair<U, U> predictionGrid(U count, U bytes) {
        // Spread each large stream over enough groups to keep its 32 KiB
        // neighbourhood hot. Few, widely strided groups thrash the cache.
        U perImage = (bytes + count - 1) / count;
        return {2 * count * ((perImage + 32767) / 32768), count * ((perImage + 127) / 128)};
    }
    size_t allocated = 0, peak = 0, limit = 0;
    std::string name;
    Context();
    ~Context();
    void open();
    void beginPaletteChoice(Device palette);
    void indexedPath();
    void endPaletteChoice() noexcept;
    void synchronize();
    void discard() noexcept;
    template<class... Args> void run(const char* name, U groups, U threads, Args... args) {
        if (!groups) return;
        // A tier-2 argument buffer has one 8-byte slot per pointer or
        // zero-extended scalar. No repacking of the frame itself is needed.
        const Wide values[] = {Wide(args)...};
        dispatch(name, groups, threads, values, sizeof(values));
    }
    void upload(Device dst, const void* src, size_t bytes);
    void download(void* dst, Device src, size_t bytes);
    void copy(Device dst, Device src, size_t bytes);
    void fill(Device dst, Byte value, size_t bytes);
    void zero(Device dst, size_t bytes) { fill(dst, 0, bytes); }
};

class Buffer {
    Context& ctx;
    Device address = 0;
    size_t capacity = 0;
public:
    explicit Buffer(Context& context) : ctx(context) {}
    ~Buffer() { reset(); }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    Device data() const { return address; }
    Device reserve(size_t bytes);
    void reset() noexcept;
    void swap(Buffer& other) noexcept {
        std::swap(address, other.address);
        std::swap(capacity, other.capacity);
    }
};

// Rotate the completed allocation out of the work set. The returned view
// remains valid during verify/decode, even when decoding unrelated packets.
class HostBuffer {
    Context& ctx;
    Buffer held;
    View current{};
public:
    explicit HostBuffer(Context& context) : ctx(context), held(context) {}
    View read(Buffer& buffer, size_t n, Device flag = 0, U* result = nullptr);
    Device upload(Buffer& staging, const Byte* data, size_t length);
    void reset() noexcept { held.reset(); current = {}; }
};
}
