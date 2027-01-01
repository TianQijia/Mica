#pragma once

// Host-only SIMD for GSC1's 12-tap signed, quantized prediction.
// Never include this header from Metal, CUDA or NVRTC translation units.
#if defined(__aarch64__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
#include <arm_neon.h>
#elif defined(_M_X64) || (defined(__x86_64__) && defined(__SSE2__))
#include <emmintrin.h>
#endif
#include <climits>

namespace mica::gsc::cpu::simd {
static_assert(sizeof(int)==4 && sizeof(short)==2 && CHAR_BIT==8,
              "GSC1 prediction requires 32-bit ints and 16-bit coefficients");

// Legal domain from gsc_fit's Neighborhood::feature:
// * nonchroma channel deltas are bounded by 255;
// * transformed chroma values lie in [-255,255], so their differences
//   are bounded by 510;
// * current-channel context deltas and the median-derived raw-color
//   predictor are bounded by 510;
// * the weighted feature is eight times an average of four of these
//   chroma differences, with nonnegative weights and a positive sum.
// Thus |f[j]| <= 4080, exactly representable as signed int16_t.
// The on-wire quantized coefficients are checked/clamped to [-3072,3072].
// Even a sum of twelve maximum products is under 151 million, so all
// partial sums and their reduction are exact in signed int32_t. No
// rounding, saturation of a legal value, or floating-point math occurs.
inline constexpr int featureBound=4080;
inline constexpr int coefficientBound=3072;
static_assert(12LL*featureBound*coefficientBound < INT_MAX);

inline int dot12Scalar(const int* f,const short* c) {
    int sum=0;
    for(unsigned j=0;j<12;++j) sum+=f[j]*int(c[j]);
    return sum;
}

inline int dot12Native(const int* f,const short* c) {
#if defined(__aarch64__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
    const int16x8_t coeff=vld1q_s16(c);
    const int16x4_t first=vmovn_s32(vld1q_s32(f));
    const int16x4_t second=vmovn_s32(vld1q_s32(f+4));
    const int16x4_t last=vmovn_s32(vld1q_s32(f+8));
    int32x4_t sum=vmull_s16(first,vget_low_s16(coeff));
    sum=vmlal_s16(sum,second,vget_high_s16(coeff));
    sum=vmlal_s16(sum,last,vld1_s16(c+8));
    return vaddvq_s32(sum);
#elif defined(_M_X64) || (defined(__x86_64__) && defined(__SSE2__))
    const __m128i first=_mm_packs_epi32(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(f)),
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(f+4)));
    const __m128i last=_mm_packs_epi32(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(f+8)),_mm_setzero_si128());
    const __m128i coeff=_mm_loadu_si128(reinterpret_cast<const __m128i*>(c));
    const __m128i tail=_mm_loadl_epi64(reinterpret_cast<const __m128i*>(c+8));
    const __m128i sum=_mm_add_epi32(_mm_madd_epi16(first,coeff),_mm_madd_epi16(last,tail));
    const __m128i pairs=_mm_add_epi32(sum,_mm_shuffle_epi32(sum,_MM_SHUFFLE(1,0,3,2)));
    return _mm_cvtsi128_si32(_mm_add_epi32(pairs,_mm_shuffle_epi32(pairs,_MM_SHUFFLE(2,3,0,1))));
#else
    return dot12Scalar(f,c);
#endif
}

inline constexpr const char* nativeName() {
#if defined(__aarch64__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
    return "ARM64 NEON";
#elif defined(_M_X64) || (defined(__x86_64__) && defined(__SSE2__))
    return "x86-64 SSE2";
#else
    return "portable scalar";
#endif
}

// The overrides are deliberately whole-build C++ flags. Do not mix
// differently compiled translation units in one library.
// MICA_GSC_FORCE_SCALAR=1 bypasses explicit SIMD. Compiler optimization
// (including auto-vectorization) is left enabled in the portable loop.
// MICA_GSC_FORCE_NATIVE=1 opts into the available explicit SIMD kernel.
// The default uses SSE2 on x86-64. Apple M4 measurements showed that the
// compiler-optimized portable loop outperformed explicit NEON in the full
// fitted codec despite a similar dot12 microbenchmark, so ARM64 defaults
// to that loop while retaining the exact, tested native NEON option.
#if defined(MICA_GSC_FORCE_SCALAR) && MICA_GSC_FORCE_SCALAR && \
    defined(MICA_GSC_FORCE_NATIVE) && MICA_GSC_FORCE_NATIVE
#error "Select either portable scalar or native SIMD for GSC1, not both"
#endif
inline constexpr bool selectNative() {
#if defined(MICA_GSC_FORCE_SCALAR) && MICA_GSC_FORCE_SCALAR
    return false;
#elif defined(MICA_GSC_FORCE_NATIVE) && MICA_GSC_FORCE_NATIVE
    return true;
#elif defined(_M_X64) || (defined(__x86_64__) && defined(__SSE2__))
    return true;
#else
    return false;
#endif
}
inline int dot12(const int* f,const short* c) {
    if constexpr(selectNative()) return dot12Native(f,c);
    else return dot12Scalar(f,c);
}
inline constexpr const char* selectedName() {
#if defined(MICA_GSC_FORCE_SCALAR) && MICA_GSC_FORCE_SCALAR
    return "forced scalar";
#else
    return selectNative()?nativeName():"portable scalar";
#endif
}
} // namespace mica::gsc::cpu::simd
