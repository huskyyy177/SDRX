#include "dsp/Simd.h"
#include <immintrin.h>

namespace sdrx::detail {
namespace {
float sum8(__m256 value) {
    __m128 sum = _mm_add_ps(_mm256_castps256_ps128(value), _mm256_extractf128_ps(value, 1));
    sum = _mm_hadd_ps(sum, sum);
    return _mm_cvtss_f32(_mm_hadd_ps(sum, sum));
}
}

float realDotAvx2(const float* taps, const float* samples, std::size_t count) {
    __m256 sum = _mm256_setzero_ps();
    std::size_t i = 0;
    for (; i + 8 <= count; i += 8)
        sum = _mm256_add_ps(sum, _mm256_mul_ps(_mm256_loadu_ps(taps + i), _mm256_loadu_ps(samples + i)));
    float result = sum8(sum);
    for (; i < count; ++i) result += taps[i] * samples[i];
    return result;
}

float blendedDotAvx2(const float* a, const float* b, float blend,
                     const float* samples, std::size_t count) {
    const __m256 fraction = _mm256_set1_ps(blend);
    __m256 sum = _mm256_setzero_ps();
    std::size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m256 first = _mm256_loadu_ps(a + i);
        const __m256 coefficients = _mm256_add_ps(first,
            _mm256_mul_ps(fraction, _mm256_sub_ps(_mm256_loadu_ps(b + i), first)));
        sum = _mm256_add_ps(sum, _mm256_mul_ps(coefficients, _mm256_loadu_ps(samples + i)));
    }
    float result = sum8(sum);
    for (; i < count; ++i) result += (a[i] + blend * (b[i] - a[i])) * samples[i];
    return result;
}

cf32 complexDotAvx2(const float* taps, const cf32* samples, std::size_t count) {
    // std::complex<float> is required to expose its real/imaginary components
    // as adjacent floats. Duplicate each coefficient for the interleaved IQ.
    const float* iq = reinterpret_cast<const float*>(samples);
    const __m256i duplicate = _mm256_setr_epi32(0, 0, 1, 1, 2, 2, 3, 3);
    __m256 sum = _mm256_setzero_ps();
    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        const __m256 coefficients = _mm256_permutevar8x32_ps(
            _mm256_castps128_ps256(_mm_loadu_ps(taps + i)), duplicate);
        sum = _mm256_add_ps(sum, _mm256_mul_ps(coefficients, _mm256_loadu_ps(iq + i * 2)));
    }
    alignas(32) float lanes[8];
    _mm256_store_ps(lanes, sum);
    float re = lanes[0] + lanes[2] + lanes[4] + lanes[6];
    float im = lanes[1] + lanes[3] + lanes[5] + lanes[7];
    for (; i < count; ++i) {
        re += taps[i] * samples[i].real();
        im += taps[i] * samples[i].imag();
    }
    return {re, im};
}

} // namespace sdrx::detail
