#include "dsp/Fft.h"
#include <pffft/pffft.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#endif

namespace sdrx {
namespace detail {
bool cpuHasAvx2() {
#if defined(_WIN32) && (defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__))
    return IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != 0;
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    return __builtin_cpu_supports("avx2");
#else
    return false;
#endif
}

using Aligned = std::unique_ptr<float, decltype(&pffft_aligned_free)>;
static Aligned buffer(std::size_t n) {
    Aligned ptr(static_cast<float*>(pffft_aligned_malloc(n * sizeof(float))), pffft_aligned_free);
    if (!ptr) throw std::bad_alloc();
    return ptr;
}
struct FftPlan {
    std::unique_ptr<PFFFT_Setup, decltype(&pffft_destroy_setup)> setup;
    Aligned work, staging;
    FftPlan(std::size_t n, pffft_transform_t type) : setup(pffft_new_setup(int(n), type), pffft_destroy_setup),
        work(buffer(type == PFFFT_REAL ? n : 2*n)), staging(nullptr, pffft_aligned_free) {
        if (!setup) throw std::runtime_error("Unable to create FFT plan");
        if (type == PFFFT_REAL) staging = buffer(n);
    }
};
void PlanDeleter::operator()(FftPlan* p) const noexcept { delete p; }
}

namespace {
void checkSize(std::size_t n, std::size_t minimum) {
    if (n < minimum || n > kMaxFftSize || (n & (n-1))) throw std::invalid_argument("Unsupported FFT size");
}
// The SIMD backend's minimum size is larger than a few of the public API's tiny transforms.
void tinyFft(cf32* data, std::size_t n) {
    for (std::size_t i=1,j=0; i<n; ++i) {
        auto bit = n/2;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i<j) std::swap(data[i], data[j]);
    }
    for (std::size_t len=2; len<=n; len*=2) {
        const auto step = std::polar(1.f, float(-kTwoPi/len));
        for (std::size_t base=0; base<n; base+=len) {
            cf32 w{1,0};
            for (std::size_t j=0; j<len/2; ++j, w*=step) {
                const auto a=data[base+j], b=w*data[base+j+len/2];
                data[base+j]=a+b; data[base+j+len/2]=a-b;
            }
        }
    }
}
}

Fft::Fft(std::size_t size) : size_(size) {
    checkSize(size, 2);
    if (size >= 32) plan_.reset(new detail::FftPlan(size, PFFFT_COMPLEX));
}
void Fft::forward(cf32* data) {
    if (!plan_) return tinyFft(data, size_);
    auto* io = reinterpret_cast<float*>(data);
    const bool copy = (reinterpret_cast<std::uintptr_t>(io) & 15u) != 0;
    if (copy) {
        if (!plan_->staging) plan_->staging = detail::buffer(2 * size_);
        io = plan_->staging.get();
        std::memcpy(io, data, size_ * sizeof(cf32));
    }
    pffft_transform_ordered(plan_->setup.get(), io, io, plan_->work.get(), PFFFT_FORWARD);
    if (copy) std::memcpy(data, io, size_ * sizeof(cf32));
}

RealFft::RealFft(std::size_t size) : size_(size) {
    checkSize(size, 32);
    plan_.reset(new detail::FftPlan(size, PFFFT_REAL));
}
void RealFft::forward(const float* time, cf32* bins) {
    auto* packed = plan_->staging.get();
    std::copy_n(time, size_, packed);
    pffft_transform_ordered(plan_->setup.get(), packed, packed, plan_->work.get(), PFFFT_FORWARD);
    bins[0] = {packed[0], 0};
    bins[size_/2] = {packed[1], 0};
    std::copy_n(packed + 2, size_ - 2, reinterpret_cast<float*>(bins + 1));
}
void RealFft::inverse(const cf32* bins, float* time) {
    auto* packed = plan_->staging.get();
    packed[0] = bins[0].real(); packed[1] = bins[size_/2].real();
    std::copy_n(reinterpret_cast<const float*>(bins + 1), size_ - 2, packed + 2);
    pffft_transform_ordered(plan_->setup.get(), packed, packed, plan_->work.get(), PFFFT_BACKWARD);
    const float scale = 1.f / float(size_);
    for (std::size_t i=0; i<size_; ++i) time[i] = packed[i] * scale;
}
} // namespace sdrx
