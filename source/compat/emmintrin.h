#pragma once
#if defined(__x86_64__)
#include_next <emmintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#include <cstring>

// SSE2 subset used by tint_texture. Keep the 16-bit wraparound and signedness.
using __m128i = int16x8_t;
inline __m128i _mm_setzero_si128() { return vdupq_n_s16(0); }
inline __m128i _mm_set1_epi16(short x) { return vdupq_n_s16(x); }
inline __m128i _mm_loadl_epi64(const __m128i* p) {
    int64x1_t low;
    std::memcpy(&low, p, sizeof(low));
    return vreinterpretq_s16_s64(vcombine_s64(low, vdup_n_s64(0)));
}
inline void _mm_storeu_si128(__m128i* p, __m128i x) { std::memcpy(p, &x, sizeof(x)); }
inline __m128i _mm_unpacklo_epi8(__m128i a, __m128i b) {
    return vreinterpretq_s16_u8(vzip1q_u8(vreinterpretq_u8_s16(a), vreinterpretq_u8_s16(b)));
}
inline __m128i _mm_unpacklo_epi64(__m128i a, __m128i b) {
    return vcombine_s16(vget_low_s16(a), vget_low_s16(b));
}
inline __m128i _mm_unpackhi_epi64(__m128i a, __m128i b) {
    return vcombine_s16(vget_high_s16(a), vget_high_s16(b));
}
inline __m128i _mm_add_epi16(__m128i a, __m128i b) { return vaddq_s16(a,b); }
inline __m128i _mm_sub_epi16(__m128i a, __m128i b) { return vsubq_s16(a,b); }
inline __m128i _mm_mullo_epi16(__m128i a, __m128i b) { return vmulq_s16(a,b); }
inline __m128i _mm_mulhi_epi16(__m128i a, __m128i b) {
    auto lo = vmull_s16(vget_low_s16(a), vget_low_s16(b));
    return vshrn_high_n_s32(vshrn_n_s32(lo, 16), vmull_high_s16(a,b), 16);
}
inline __m128i _mm_mulhi_epu16(__m128i a, __m128i b) {
    auto x = vreinterpretq_u16_s16(a), y = vreinterpretq_u16_s16(b);
    auto lo = vmull_u16(vget_low_u16(x), vget_low_u16(y));
    return vreinterpretq_s16_u16(vshrn_high_n_u32(vshrn_n_u32(lo, 16), vmull_high_u16(x,y), 16));
}
#define _mm_slli_epi16(x, n) vshlq_n_s16(x, n)
#define _mm_srli_epi16(x, n) vreinterpretq_s16_u16(vshrq_n_u16(vreinterpretq_u16_s16(x), n))
inline __m128i _mm_packus_epi16(__m128i a, __m128i b) {
    return vreinterpretq_s16_u8(vcombine_u8(vqmovun_s16(a), vqmovun_s16(b)));
}
inline int _mm_cvtsi128_si32(__m128i a) { return vgetq_lane_s32(vreinterpretq_s32_s16(a), 0); }
#endif
