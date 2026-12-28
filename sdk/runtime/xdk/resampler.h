#pragma once
// the voices' resampler: a curve through the 8 samples around the point, as measured on a console
#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

#include <cstdint>

#include "xdk/mix_kernels.h"

namespace dsound {

struct Resampler {
    static constexpr uint32_t kPoints = 8;

    // t: how far the point is from the 4th sample to the 5th. Lagrange's weights
    explicit Resampler(float t) {
        // one over the product of a sample's distances to the others
        static constexpr float kApart[kPoints] = {-1 / 5040.0f, 1 / 720.0f,  -1 / 240.0f, 1 / 144.0f,
                                                  -1 / 144.0f,  1 / 240.0f, -1 / 720.0f, 1 / 5040.0f};
        float at = 3 + t;
        float before = 1;
        for (uint32_t i = 0; i < kPoints; i++) {
            weight_[i] = before * kApart[i];
            before *= at - float(i);
        }
        float after = 1;
        for (uint32_t i = kPoints; i-- > 0;) {
            weight_[i] *= after;
            after *= at - float(i);
        }
    }

    // oldest sample first
    float Run(const float* samples) const {
#if !(defined(__x86_64__) || defined(_M_X64))
        float four[4];
        for (uint32_t i = 0; i < 4; i++) four[i] = weight_[i] * samples[i] + weight_[i + 4] * samples[i + 4];
#else
        __m128 low = _mm_mul_ps(_mm_loadu_ps(weight_), _mm_loadu_ps(samples));
        __m128 high = _mm_mul_ps(_mm_loadu_ps(weight_ + 4), _mm_loadu_ps(samples + 4));
        float four[4];
        _mm_storeu_ps(four, _mm_add_ps(low, high));
#endif
        return four[0] + four[1] + four[2] + four[3];
    }

    // the weights of four points, low half and high half of each
    struct Weights {
        __m128 low[4];
        __m128 high[4];
    };
    static_assert(kPoints == 8);

    // n points as above, rounded up to four
    static void Weigh(float* t, Weights* out, uint32_t n) {
        static constexpr float kApart[kPoints] = {-1 / 5040.0f, 1 / 720.0f,  -1 / 240.0f, 1 / 144.0f,
                                                  -1 / 144.0f,  1 / 240.0f, -1 / 720.0f, 1 / 5040.0f};
        for (uint32_t i = n; i % 4; i++) t[i] = 0;
        for (uint32_t i = 0; i < n; i += 4) {
            __m128 at = _mm_add_ps(_mm_set1_ps(3), _mm_loadu_ps(t + i));
            __m128 from[kPoints];
            for (uint32_t k = 0; k < kPoints; k++) from[k] = _mm_sub_ps(at, _mm_set1_ps(float(k)));
            __m128 w[kPoints];
            __m128 before = _mm_set1_ps(1);
            for (uint32_t k = 0; k < kPoints; k++) {
                w[k] = _mm_mul_ps(before, _mm_set1_ps(kApart[k]));
                before = _mm_mul_ps(before, from[k]);
            }
            __m128 after = _mm_set1_ps(1);
            for (uint32_t k = kPoints; k-- > 0;) {
                w[k] = _mm_mul_ps(w[k], after);
                after = _mm_mul_ps(after, from[k]);
            }
            _MM_TRANSPOSE4_PS(w[0], w[1], w[2], w[3]);
            _MM_TRANSPOSE4_PS(w[4], w[5], w[6], w[7]);
            Weights& to = out[i / 4];
            for (uint32_t k = 0; k < 4; k++) {
                to.low[k] = w[k];
                to.high[k] = w[4 + k];
            }
        }
    }

    // first: where each point's oldest sample is
    static void Run(const Weights* weights, const float* samples, const uint32_t* first, float* out, uint32_t n) {
        uint32_t i = 0;
        for (; i + 4 <= n; i += 4) {
            const Weights& w = weights[i / 4];
            __m128 s[4];
            for (uint32_t k = 0; k < 4; k++) {
                const float* x = samples + first[i + k];
                s[k] = MulAdd(_mm_mul_ps(w.low[k], _mm_loadu_ps(x)), w.high[k], _mm_loadu_ps(x + 4));
            }
            _MM_TRANSPOSE4_PS(s[0], s[1], s[2], s[3]);
            _mm_storeu_ps(out + i, _mm_add_ps(_mm_add_ps(_mm_add_ps(s[0], s[1]), s[2]), s[3]));
        }
        for (; i < n; i++) {
            const Weights& w = weights[i / 4];
            const float* x = samples + first[i];
            float four[4];
            _mm_storeu_ps(four, MulAdd(_mm_mul_ps(w.low[i % 4], _mm_loadu_ps(x)), w.high[i % 4], _mm_loadu_ps(x + 4)));
            out[i] = four[0] + four[1] + four[2] + four[3];
        }
    }

private:
    float weight_[kPoints];
};

}  // namespace dsound
