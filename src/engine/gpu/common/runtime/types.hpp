#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mica::gsc {
using Byte = unsigned char;
using Bytes = std::vector<Byte>;
using U = uint32_t;
using Wide = uint64_t;
using Device = uint64_t;
using Error = std::runtime_error;
struct BudgetError : Error { using Error::Error; };
// Only positive backend availability failures during device setup use this
// exception. Data, codec, checksum, resource integrity and compute errors do not.
struct BackendUnavailable : Error { using Error::Error; };

inline void check(bool ok, const char* message) {
    if (!ok) throw Error(message);
}

// Non-owning, contiguous host data. An encoded view survives decode and
// verify calls, up to the next encode. Raster views last until the next
// raster download. A client retaining several results can call copy().
struct View {
    const Byte* data;
    size_t size;
    Bytes copy() const { return size ? Bytes(data, data+size) : Bytes{}; }
};

}
