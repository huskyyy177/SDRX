#pragma once

#include "core/Types.h"
#include <memory>

namespace sdrx {
namespace detail {
struct FftPlan;
struct PlanDeleter { void operator()(FftPlan*) const noexcept; };
using PlanPtr = std::unique_ptr<FftPlan, PlanDeleter>;
bool cpuHasAvx2();
}

// Reusable single-worker plans. Callers need not align their spans.
class Fft {
public:
    explicit Fft(std::size_t size);
    std::size_t size() const { return size_; }
    static bool avx2Available() { return detail::cpuHasAvx2(); }
    void forward(cf32* data); // Unnormalized, natural order.
private:
    std::size_t size_;
    detail::PlanPtr plan_;
};

class RealFft {
public:
    explicit RealFft(std::size_t size); // Power of two, at least 32.
    void forward(const float* time, cf32* bins); // N/2+1 bins, including DC and Nyquist.
    void inverse(const cf32* bins, float* time); // Normalized by N.
private:
    std::size_t size_;
    detail::PlanPtr plan_;
};
} // namespace sdrx
