#pragma once
#include "../../archive/formats/formats.hpp"
#include <functional>

namespace shp {
// Accept 256 KiB..2 MiB, level 1..19. On failure out is unchanged.
// Every successful frame has already been decoded and compared on the CPU.
bool gpuZstd(const Bytes& input,Bytes& out,int level);

namespace zstdgpu {
struct Config {
    uint32_t n,first,depth,maxMatch;
    uint32_t words() const { return first+((n+32767)/32768)*32768; }
};
static_assert(sizeof(Config)==16);
// Consume the GPU results in place before the backend unmaps the buffer.
using Visitor=std::function<bool(const uint32_t*)>;
bool matches(const Bytes& bytes,const Config& cfg,const Visitor& visit);
}
}
