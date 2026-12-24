#pragma once
// the voice mix's inner loops, four samples at a time
#include <xmmintrin.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include <cstdint>

namespace dsound {

inline __m128 MulAdd(__m128 sum, __m128 a, __m128 b) {
#if defined(__aarch64__)
    return vfmaq_f32(sum, a, b);
#else
    return _mm_add_ps(sum, _mm_mul_ps(a, b));
#endif
}

inline bool AllZero(const float* x, uint32_t n) {
    uint32_t i = 0;
    __m128 seen = _mm_setzero_ps();
    for (; i + 4 <= n; i += 4) seen = _mm_or_ps(seen, _mm_cmpneq_ps(_mm_loadu_ps(x + i), _mm_setzero_ps()));
    if (_mm_movemask_ps(seen)) return false;
    for (; i < n; i++) {
        if (x[i] != 0) return false;
    }
    return true;
}

// every stride-th of the 16 bit samples, 1.0 at 32768
inline void FromShorts(const int16_t* in, uint32_t stride, float* out, uint32_t n) {
    uint32_t i = 0;
#if defined(__aarch64__)
    constexpr int kBits = 15;
    if (stride == 1) {
        for (; i + 8 <= n; i += 8) {
            int16x8_t s = vld1q_s16(in + i);
            vst1q_f32(out + i, vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(s)), kBits));
            vst1q_f32(out + i + 4, vcvtq_n_f32_s32(vmovl_high_s16(s), kBits));
        }
    } else if (stride == 2) {
        // the last pair may end the memory: the second channel's pointer is one sample further on
        for (; i + 8 < n; i += 8) {
            int16x8_t s = vld2q_s16(in + size_t(i) * 2).val[0];
            vst1q_f32(out + i, vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(s)), kBits));
            vst1q_f32(out + i + 4, vcvtq_n_f32_s32(vmovl_high_s16(s), kBits));
        }
    }
#endif
    for (; i < n; i++) out[i] = float(in[size_t(i) * stride]) * (1 / 32768.0f);
}

inline void Add(float* out, const float* in, uint32_t n, float gain) {
    __m128 g = _mm_set1_ps(gain);
    uint32_t i = 0;
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(out + i, MulAdd(_mm_loadu_ps(out + i), _mm_loadu_ps(in + i), g));
    for (; i < n; i++) out[i] += in[i] * gain;
}

// the gain grows by step a sample
inline void AddGliding(float* out, const float* in, uint32_t n, float gain, float step) {
    __m128 g = _mm_add_ps(_mm_set1_ps(gain), _mm_mul_ps(_mm_setr_ps(0, 1, 2, 3), _mm_set1_ps(step)));
    __m128 four = _mm_set1_ps(step * 4);
    uint32_t i = 0;
    for (; i + 4 <= n; i += 4) {
        _mm_storeu_ps(out + i, MulAdd(_mm_loadu_ps(out + i), _mm_loadu_ps(in + i), g));
        g = _mm_add_ps(g, four);
    }
    for (; i < n; i++) out[i] += in[i] * (gain + step * float(i));
}

// rows of n samples to n samples of rows
inline void Transpose(const float* in, float* out, uint32_t n, uint32_t rows) {
    uint32_t i = 0;
    for (; i + 4 <= n; i += 4) {
        uint32_t r = 0;
        for (; r + 4 <= rows; r += 4) {
            __m128 a = _mm_loadu_ps(in + size_t(r) * n + i);
            __m128 b = _mm_loadu_ps(in + size_t(r + 1) * n + i);
            __m128 c = _mm_loadu_ps(in + size_t(r + 2) * n + i);
            __m128 d = _mm_loadu_ps(in + size_t(r + 3) * n + i);
            _MM_TRANSPOSE4_PS(a, b, c, d);
            _mm_storeu_ps(out + size_t(i) * rows + r, a);
            _mm_storeu_ps(out + size_t(i + 1) * rows + r, b);
            _mm_storeu_ps(out + size_t(i + 2) * rows + r, c);
            _mm_storeu_ps(out + size_t(i + 3) * rows + r, d);
        }
        for (; r < rows; r++) {
            for (uint32_t k = 0; k < 4; k++) out[size_t(i + k) * rows + r] = in[size_t(r) * n + i + k];
        }
    }
    for (; i < n; i++) {
        for (uint32_t r = 0; r < rows; r++) out[size_t(i) * rows + r] = in[size_t(r) * n + i];
    }
}

}  // namespace dsound
