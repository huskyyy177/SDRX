#pragma once

#include "core/Types.h"
#include <cstddef>

namespace sdrx::detail {

// Coefficients and samples are contiguous and may be unaligned. Keep the AVX2
// implementation in its own translation unit so older CPUs retain a safe path.
using RealDot = float (*)(const float*, const float*, std::size_t);
using BlendedDot = float (*)(const float*, const float*, float, const float*, std::size_t);
using ComplexDot = cf32 (*)(const float*, const cf32*, std::size_t);
struct FirKernels {
    RealDot real;
    BlendedDot blended;
    ComplexDot complex;
    bool avx2;
};
const FirKernels& firKernels();
float realDotScalar(const float*, const float*, std::size_t);
float blendedDotScalar(const float*, const float*, float, const float*, std::size_t);
cf32 complexDotScalar(const float*, const cf32*, std::size_t);
float realDotAvx2(const float*, const float*, std::size_t);
float blendedDotAvx2(const float*, const float*, float, const float*, std::size_t);
cf32 complexDotAvx2(const float*, const cf32*, std::size_t);

} // namespace sdrx::detail
