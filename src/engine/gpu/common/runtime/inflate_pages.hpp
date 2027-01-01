#pragma once
#include <algorithm>
#include <cstdint>

namespace mica::gsc::png {
// A page holds 512 DEFLATE tokens. Filtered or run-length encoded PNGs can
// use less than four bits per token. Exhausting pages for a single stream
// causes a direct, sequential replay of that stream on one SIMD group.
// Size a bounded extension from the known input and inflated lengths. Never
// take more than a quarter of the remaining budget, or change wire limits.
constexpr unsigned inflatePages(unsigned base, unsigned input, unsigned raw,
                                unsigned pageBytes, uint64_t fixed, uint64_t available) {
    const uint64_t required = fixed + uint64_t(base) * pageBytes;
    if (available <= required || raw <= 2ull * input) return base;
    const auto room = std::min<uint64_t>((available-required)/4, 64ull << 20);
    // A new DEFLATE block starts on a fresh page. Account for partially
    // filled tails at the common 16 KiB boundary. Keep both caps even for
    // very fragmented streams. Failure to form a chain still uses the
    // bounded direct reader.
    const auto tails=(uint64_t(raw)+16383)/16384;
    const auto extra = std::min<uint64_t>(input/768, (raw-2ull*input+511)/512+tails);
    return base + unsigned(std::min<uint64_t>(extra, room/pageBytes));
}
} // namespace mica::gsc::png
