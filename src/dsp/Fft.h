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

// Each FFTW plan and its scratch buffers belong to one caller at a time.
// Large transforms may use internal worker threads. No caller alignment required.
struct FftResources {
    unsigned budget=1, clients=0, active=0, peak=0;
};
class Fft {
public:
    explicit Fft(std::size_t size);
    std::size_t size() const { return size_; }
    static bool avx2Available() { return detail::cpuHasAvx2(); }
    void forward(cf32* data); // Unnormalized, natural order.
    // The spectrum engine can window straight into this plan's aligned storage.
    // The returned result is valid until the next use of this plan.
    cf32* input() noexcept;
    const cf32* executePrepared();
    unsigned lastWorkers() const noexcept;
    static FftResources resources();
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
