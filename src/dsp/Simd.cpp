#include "dsp/Simd.h"
#include "dsp/Fft.h"

namespace sdrx::detail {

float realDotScalar(const float* taps, const float* samples, std::size_t count) {
    double sum = 0.0;
    for (std::size_t i = 0; i < count; ++i) sum += taps[i] * samples[i];
    return static_cast<float>(sum);
}

float blendedDotScalar(const float* a, const float* b, float blend,
                       const float* samples, std::size_t count) {
    double sum = 0.0;
    for (std::size_t i = 0; i < count; ++i)
        sum += (a[i] + blend * (b[i] - a[i])) * samples[i];
    return static_cast<float>(sum);
}

cf32 complexDotScalar(const float* taps, const cf32* samples, std::size_t count) {
    double re = 0.0, im = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        re += taps[i] * samples[i].real();
        im += taps[i] * samples[i].imag();
    }
    return {static_cast<float>(re), static_cast<float>(im)};
}

const FirKernels& firKernels() {
#ifdef SDRX_SCALAR_ONLY
    static const FirKernels kernels{realDotScalar,blendedDotScalar,complexDotScalar,false};
#else
    static const FirKernels kernels = cpuHasAvx2()
        ? FirKernels{realDotAvx2, blendedDotAvx2, complexDotAvx2, true}
        : FirKernels{realDotScalar, blendedDotScalar, complexDotScalar, false};
#endif
    return kernels;
}

} // namespace sdrx::detail
