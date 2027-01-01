#include "../../src/engine/gpu/metal/runtime/inflate_pages.hpp"

using gsc_metal::inflatePages;
constexpr unsigned pageBytes = 516 * 4;
constexpr unsigned base = 84559, input = 21597979, raw = 97328967;
constexpr uint64_t scratch = 400000000, minimum = scratch + uint64_t(base)*pageBytes;
static_assert(inflatePages(base,input,raw,pageBytes,scratch,minimum-1) == base);
static_assert(inflatePages(base,input,raw,pageBytes,scratch,minimum+3*pageBytes) == base);
static_assert(inflatePages(base,input,raw,pageBytes,scratch,minimum+4*pageBytes) == base+1);
static_assert(inflatePages(base,input,2*input,pageBytes,scratch,1ull<<32) == base);
static_assert(inflatePages(base,input,raw,pageBytes,scratch,1ull<<32) >= 84887);
static_assert(inflatePages(base,input,raw,pageBytes,scratch,1ull<<32) <= base+(64u<<20)/pageBytes);
static_assert(inflatePages(base,160u<<20,960u<<20,pageBytes,scratch,1ull<<36) == base+(64u<<20)/pageBytes);
