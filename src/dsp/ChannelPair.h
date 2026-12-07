#pragma once
#include "core/Types.h"
// Two independent lanes within a feedback step. SSE2 is baseline on x86-64.
// Time remains ordered for PLL decisions, notch delays and AGC hang counters.
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif
namespace sdrx::detail {
class ChannelPair {
public:
#if defined(_M_X64) || defined(__SSE2__)
    ChannelPair(double a = 0, double b = 0) : v_(_mm_setr_pd(a,b)) {}
    double first() const { return _mm_cvtsd_f64(v_); }
    double second() const { return _mm_cvtsd_f64(_mm_unpackhi_pd(v_,v_)); }
    ChannelPair operator+(ChannelPair b) const { return ChannelPair(_mm_add_pd(v_, b.v_)); }
    ChannelPair operator-(ChannelPair b) const { return ChannelPair(_mm_sub_pd(v_, b.v_)); }
    ChannelPair operator*(ChannelPair b) const { return ChannelPair(_mm_mul_pd(v_, b.v_)); }
    ChannelPair operator*(double k) const { return ChannelPair(_mm_mul_pd(v_,_mm_set1_pd(k))); }
    ChannelPair conjugate() const { return ChannelPair(_mm_xor_pd(v_, _mm_setr_pd(0.0, -0.0))); }
    ChannelPair multiplyComplex(ChannelPair b) const {
        const auto cross = _mm_mul_pd(_mm_shuffle_pd(v_, v_, 1), _mm_unpackhi_pd(b.v_, b.v_));
        const auto real = _mm_mul_pd(v_, _mm_unpacklo_pd(b.v_, b.v_));
        return ChannelPair(_mm_add_pd(real, _mm_xor_pd(cross, _mm_setr_pd(-0.0, 0.0))));
    }
private:
    explicit ChannelPair(__m128d v) : v_(v) {}
    __m128d v_;
#else
    ChannelPair(double a = 0, double b = 0) : a_(a),b_(b) {}
    double first() const { return a_; }
    double second() const { return b_; }
    ChannelPair operator+(ChannelPair b) const { return {a_+b.a_,b_+b.b_}; }
    ChannelPair operator-(ChannelPair b) const { return {a_-b.a_,b_-b.b_}; }
    ChannelPair operator*(ChannelPair b) const { return {a_*b.a_,b_*b.b_}; }
    ChannelPair operator*(double k) const { return {a_*k,b_*k}; }
    ChannelPair conjugate() const { return {a_, -b_}; }
    ChannelPair multiplyComplex(ChannelPair b) const { return {a_*b.a_ - b_*b.b_, a_*b.b_ + b_*b.a_}; }
private:
    double a_,b_;
#endif
public:
    template <class T> explicit ChannelPair(std::complex<T> z) : ChannelPair(z.real(), z.imag()) {}
    double dot(ChannelPair b) const { const auto p = *this * b; return p.first() + p.second(); }
    cf32 iq() const { return {static_cast<float>(first()), static_cast<float>(second())}; }
};
inline ChannelPair smoothPair(ChannelPair input, ChannelPair state, double alpha) {
    return state + (input-state)*alpha;
}
} // namespace sdrx::detail
