#pragma once
// harness only: the SSE the mixer uses, in NEON where there is none
#if defined(__SSE__)
#include_next <xmmintrin.h>
#else
#include <arm_neon.h>

using __m128 = float32x4_t;

inline __m128 _mm_setzero_ps() { return vdupq_n_f32(0); }
inline __m128 _mm_set1_ps(float x) { return vdupq_n_f32(x); }
inline __m128 _mm_setr_ps(float a, float b, float c, float d) { return __m128{a, b, c, d}; }
inline __m128 _mm_loadu_ps(const float* p) { return vld1q_f32(p); }
inline void _mm_storeu_ps(float* p, __m128 a) { vst1q_f32(p, a); }
inline __m128 _mm_add_ps(__m128 a, __m128 b) { return vaddq_f32(a, b); }
inline __m128 _mm_sub_ps(__m128 a, __m128 b) { return vsubq_f32(a, b); }
inline __m128 _mm_mul_ps(__m128 a, __m128 b) { return vmulq_f32(a, b); }
inline __m128 _mm_or_ps(__m128 a, __m128 b) {
    return vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(a), vreinterpretq_u32_f32(b)));
}
inline __m128 _mm_cmpneq_ps(__m128 a, __m128 b) { return vreinterpretq_f32_u32(vmvnq_u32(vceqq_f32(a, b))); }
// which signs are set, a bit each
inline int _mm_movemask_ps(__m128 a) {
    static constexpr int32_t kShift[4] = {0, 1, 2, 3};
    return int(vaddvq_u32(vshlq_u32(vshrq_n_u32(vreinterpretq_u32_f32(a), 31), vld1q_s32(kShift))));
}

#define _MM_TRANSPOSE4_PS(a, b, c, d)                                              \
    do {                                                                           \
        float32x4x2_t ab_ = vtrnq_f32(a, b);                                       \
        float32x4x2_t cd_ = vtrnq_f32(c, d);                                       \
        (a) = vcombine_f32(vget_low_f32(ab_.val[0]), vget_low_f32(cd_.val[0]));    \
        (b) = vcombine_f32(vget_low_f32(ab_.val[1]), vget_low_f32(cd_.val[1]));    \
        (c) = vcombine_f32(vget_high_f32(ab_.val[0]), vget_high_f32(cd_.val[0]));  \
        (d) = vcombine_f32(vget_high_f32(ab_.val[1]), vget_high_f32(cd_.val[1]));  \
    } while (0)
#endif
