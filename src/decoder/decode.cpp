// Standalone SHC C ABI. No files, model paths, AppKit, Metal or image encoders
// are needed to reconstruct RGB or straight RGBA pixels. Zero-copy input and caller-owned output.
#include "shc.h"
#include "../image_limits.hpp"
#include <cstdint>
#include <cstring>
#include <new>
#include <memory>
#include "../image/native/sra.hpp"
#include <zlib.h>
#include "weights.inc"
#include "../image/native/learn.hpp"

// Some shared translation units also contain the *encoder*. A call to their
// private Metal training entry point must fail closed in a decoder-only build.
// This function is unreachable from the ABI entry points and dead-stripped.
int shlearn::fit(const Bins&, Weight*, int, double&) { return 1; }

using B = unsigned char;
using Decode = int(int, const B*, size_t, int, int, B*);
extern "C" {
    extern Decode pyr_decode, ctx_decode, fast_decode, chr_decode, den_decode,
                  tur_decode, fit_decode, pri_decode, pro_decode, dic_decode,
                  fus_decode, qc_decode, mgd_decode, viv_decode, hue_decode, spd_decode;
    int pyr_init(const B*, size_t, int);
    int ctx_init(const B*, size_t);
}

namespace {
// An archive-mode file carries the winning stream's own signature. The CPU
// and Metal variants use the same bitstream, as do the QCH1 effort presets.
struct Codec {
    const char* tag;
    Decode* run;
};
constexpr Codec codecs[] = {
    {"FUS1", fus_decode}, {"DIC1", dic_decode}, {"MGD1", mgd_decode},
    {"VIV1", viv_decode}, {"HUE1", hue_decode}, {"SPD1", spd_decode},
    {"QCH1", qc_decode}, {"TUR1", tur_decode}, {"FIT1", fit_decode},
    {"PRI1", pri_decode}, {"PRO1", pro_decode}, {"CHR1", chr_decode},
    {"DEN1", den_decode}, {"SHC1", ctx_decode}, {"PYM1", pyr_decode},
    {"PYF1", fast_decode}
};
uint32_t little32(const B* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
uint32_t crc(const B* p, size_t n) {
    return static_cast<uint32_t>(crc32(0, p, static_cast<uInt>(n)));
}
struct Header {
    Decode* run = nullptr;
    unsigned w = 0, h = 0;
    const B* inner = nullptr;
    size_t innerSize = 0;
};

int inspect(const B* src, size_t n, Header& hd) {
    if (!src) return SHC_INVALID_ARGUMENT;
    if (n < 29 || n > 512u * 1024 * 1024) return SHC_INVALID_SIZE;
    // Unwrap exactly once. Only a complete legacy RGB stream is legal inside.
    if (shalpha::matches(src, n)) {
        uint32_t w, h;
        const B* inner;
        size_t span;
        int status = shalpha::unwrap(src, n, inner, span, w, h);
        if (status) return status;
        src = inner;
        n = span;
    }
    hd.inner = src;
    hd.innerSize = n;
    for (const Codec& codec : codecs) {
        if (std::memcmp(src, codec.tag, 4) == 0) {
            hd.run = codec.run;
            break;
        }
    }
    if (!hd.run) return SHC_UNSUPPORTED;
    hd.w = little32(src + 8);
    hd.h = little32(src + 12);
    // Metadata inspection never depends on fluctuating system memory.
    if (!shlimit::dimensions(hd.w, hd.h)) return SHC_INVALID_SIZE;
#ifdef __EMSCRIPTEN__
    // Keep this WebAssembly build within the existing 1 GiB linear heap.
    if (uint64_t(hd.w) * hd.h > 32000000) return SHC_INVALID_SIZE;
#endif
    if (crc(src, n - 4) != little32(src + n - 4)) return SHC_FILE_CHECKSUM;
    return SHC_OK;
}

// The shared neural parameters are immutable after first use. C++ local
// static initialization synchronizes callers without serializing decoding.
int prepare(Decode* run, int& threads) {
    if (run == pyr_decode || run == fast_decode) {
        static const int status = pyr_init(pyramidWeights, sizeof(pyramidWeights), 0);
        threads = run == fast_decode ? 8 : 1;  // Number of arithmetic lanes.
        return status;
    }
    if (run == ctx_decode) {
        static const int status = ctx_init(contextWeights, sizeof(contextWeights));
        threads = 1;
        return status;
    }
    return 0;
}
}

extern "C" int shc_info(const B* src, size_t n, unsigned* width, unsigned* height) {
    if (!width || !height || width == height) return SHC_INVALID_ARGUMENT;
    Header hd;
    const int status = inspect(src, n, hd);
    if (status != SHC_OK) return status;
    *width = hd.w;
    *height = hd.h;
    return SHC_OK;
}

static int pixels(const B* src, size_t n, B* rgb, size_t capacity, int threads, bool rgba) {
    if (!rgb || threads < 1 || threads > 8) return SHC_INVALID_ARGUMENT;
    Header hd;
    const int status = inspect(src, n, hd);
    if (status != SHC_OK) return status;
    const size_t count = size_t(hd.w) * hd.h;
    const size_t length = count * (rgba ? 4 : 3);
    if (capacity < length) return SHC_BUFFER_TOO_SMALL;
    const auto in = reinterpret_cast<uintptr_t>(src);
    const auto out = reinterpret_cast<uintptr_t>(rgb);
    if (out >= in ? out - in < n : in - out < length) return SHC_INVALID_ARGUMENT;
    try {
#ifndef __EMSCRIPTEN__
        if (!shlimit::fits(hd.w, hd.h, n)) return SHC_OUT_OF_MEMORY;
#endif
        // Even RGB consumers reject an invalid alpha stream.
        std::unique_ptr<B[]> alpha;
        if (hd.inner != src) {
            alpha.reset(new B[count]);
            int rc = shalpha::decode_unwrapped(src, n, hd.inner, hd.innerSize, hd.w, hd.h, alpha.get(), count);
            if (rc) return rc;
        }
        if (prepare(hd.run, threads) != 0 ||
            hd.run(threads, hd.inner, hd.innerSize - 8, int(hd.w), int(hd.h), rgb) != 0)
            return SHC_INVALID_STREAM;
        if (crc(rgb, count * 3) != little32(hd.inner + hd.innerSize - 8)) return SHC_PIXEL_CHECKSUM;
        if (rgba) {
            // Expand in place backwards. Never multiply RGB by alpha, even at A=0.
            for (size_t i = count; i-- > 0;) {
                const B r = rgb[3*i], g = rgb[3*i+1], b = rgb[3*i+2];
                rgb[4*i] = r; rgb[4*i+1] = g; rgb[4*i+2] = b;
                rgb[4*i+3] = alpha ? alpha[i] : 255;
            }
        }
        return SHC_OK;
    } catch (const std::bad_alloc&) {
        return SHC_OUT_OF_MEMORY;
    } catch (...) {
        return SHC_INVALID_STREAM;
    }
}

extern "C" int shc_decode(const B* src, size_t n, B* rgb, size_t capacity, int threads) {
    return pixels(src, n, rgb, capacity, threads, false);
}

extern "C" int shc_decode_rgba(const B* src, size_t n, B* rgba, size_t capacity, int threads) {
    return pixels(src, n, rgba, capacity, threads, true);
}
