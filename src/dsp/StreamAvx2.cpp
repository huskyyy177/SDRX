#include "dsp/StreamKernels.h"
#include <xsimd/xsimd.hpp>
#include <immintrin.h>
#include <algorithm>
#include <array>
#include <type_traits>
#include <cmath>
#include <limits>
#include <numbers>

namespace sdrx::detail {
namespace {
using Float = xsimd::batch<float, xsimd::avx2>;
using Complex = xsimd::batch<cf32, xsimd::avx2>;
constexpr auto lanes = Float::size;

void mix(const cf32* in, cf32* out, std::size_t n, Oscillator& phase, Oscillator step) {
    // Jump in double precision. Only the IQ multiplication rounds to float.
    alignas(32) cf32 offsets[lanes];
    Oscillator stride{1, 0};
    for (auto& v : offsets) { v = static_cast<cf32>(stride); stride *= step; }
    const auto offsets8 = Complex::load_aligned(offsets);
    std::size_t i = 0;
    for (; i + lanes <= n; i += lanes) {
        const auto rotation = offsets8 * Complex(static_cast<cf32>(phase));
        (Complex::load_unaligned(in+i) * rotation).store_unaligned(out+i);
        phase *= stride;
    }
    if (i < n) scalarStreams().mix(in+i, out+i, n-i, phase, step);
}
void detect(const cf32* in, float* a, float* b, std::size_t n, Detector mode, float scale) {
    std::size_t i = 0;
    for (; i + lanes <= n; i += lanes) {
        const auto z = Complex::load_unaligned(in+i);
        Float value = z.real();
        if (mode == Detector::Envelope) value = xsimd::sqrt(xsimd::norm(z));
        else if (mode == Detector::Power) value = xsimd::norm(z);
        else if (mode == Detector::Iq) (z.imag()*scale).store_unaligned(b+i);
        (value*scale).store_unaligned(a+i);
    }
    if (i < n) scalarStreams().detect(in+i, a+i, b ? b+i : nullptr, n-i, mode, scale);
}
void fm(const cf32* in, float* out, std::size_t n, cf32& previous, float gain) {
    const auto lagIndex=_mm256_setr_epi32(0,0,1,2,3,4,5,6);
    const auto discriminate = [&](const cf32* samples) {
        const auto z=Complex::load_unaligned(samples);
        const auto lag=[&](Float v, float first) { return Float(_mm256_blend_ps(_mm256_permutevar8x32_ps(v,lagIndex),_mm256_set1_ps(first),1)); };
        const auto product=z*xsimd::conj(Complex(lag(z.real(),previous.real()),lag(z.imag(),previous.imag())));
        const auto zero=(product.real()==Float(0)) & (product.imag()==Float(0));
        return xsimd::atan2(product.imag(),xsimd::select(zero,Float(1),product.real()))*gain;
    };
    std::size_t i=0;
    for (; i+lanes<=n; i+=lanes) {
        discriminate(in+i).store_unaligned(out+i);
        previous=in[i+lanes-1];
    }
    if (i<n) {
        alignas(32) cf32 tail[lanes]{};
        alignas(32) float values[lanes];
        std::copy_n(in+i,n-i,tail);
        discriminate(tail).store_aligned(values);
        std::copy_n(values,n-i,out+i);
        previous=in[n-1];
    }
}
__m256d powers(double p) { const double p2=p*p; return _mm256_setr_pd(p, p2, p2*p, p2*p2); }
double last(__m256d x) { return _mm_cvtsd_f64(_mm256_extractf128_pd(_mm256_permute_pd(x, 15), 1)); }
// Four consecutive outputs of y[i] = input[i] + p*y[i-1]. The carry is the
// last double in the preceding vector, including at a caller's block boundary.
__m256d recurrence(__m256d x, double p, __m256d carryPowers, double& carry) {
    const auto lag1 = _mm256_blend_pd(_mm256_permute4x64_pd(x, _MM_SHUFFLE(2,1,0,0)), _mm256_setzero_pd(), 1);
    x = _mm256_add_pd(x, _mm256_mul_pd(lag1, _mm256_set1_pd(p)));
    const auto lag2 = _mm256_blend_pd(_mm256_permute4x64_pd(x, _MM_SHUFFLE(1,0,0,0)), _mm256_setzero_pd(), 3);
    x = _mm256_add_pd(x, _mm256_mul_pd(lag2, _mm256_set1_pd(p*p)));
    x = _mm256_add_pd(x, _mm256_mul_pd(carryPowers, _mm256_set1_pd(carry)));
    carry = last(x);
    return x;
}
void filter(float* samples, std::size_t n, AudioState& s, double alpha, bool track, bool use, double pole) {
    const auto lp = powers(1-alpha), hp = powers(pole);
    std::size_t i = 0;
    for (; i+4 <= n; i+=4) {
        auto x = _mm256_cvtps_pd(_mm_loadu_ps(samples+i));
        if (track) {
            const auto low = recurrence(_mm256_mul_pd(x,_mm256_set1_pd(alpha)),1-alpha,lp,s.low);
            if (use) x=low;
        }
        const auto previous = _mm256_blend_pd(_mm256_permute4x64_pd(x,_MM_SHUFFLE(2,1,0,0)), _mm256_set1_pd(s.previousInput), 1);
        s.previousInput=last(x);
        const auto y = recurrence(_mm256_sub_pd(x,previous),pole,hp,s.dc);
        _mm_storeu_ps(samples+i,_mm256_cvtpd_ps(y));
    }
    if (i<n) scalarStreams().filter(samples+i,n-i,s,alpha,track,use,pole);
}
void gate(const float* in, float* out, std::size_t n, GateLayout layout, double& state, double target, double pole) {
    const auto coefficients = powers(pole);
    std::size_t i=0;
    for (; i+4<=n; i+=4) {
        const auto ramp = _mm256_add_pd(_mm256_set1_pd(target), _mm256_mul_pd(coefficients,_mm256_set1_pd(state-target)));
        state=last(ramp);
        const auto gain=_mm256_cvtpd_ps(ramp);
        if (layout == GateLayout::Stereo) {
            _mm_storeu_ps(out+2*i,_mm_mul_ps(_mm_loadu_ps(in+2*i),_mm_unpacklo_ps(gain,gain)));
            _mm_storeu_ps(out+2*i+4,_mm_mul_ps(_mm_loadu_ps(in+2*i+4),_mm_unpackhi_ps(gain,gain)));
        } else {
            const auto x=layout == GateLayout::Mono ? _mm_loadu_ps(in+i) :
                _mm_mul_ps(_mm_set1_ps(0.5f),_mm_hadd_ps(_mm_loadu_ps(in+2*i),_mm_loadu_ps(in+2*i+4)));
            _mm_storeu_ps(out+i,_mm_mul_ps(x,gain));
        }
    }
    if (i<n) scalarStreams().gate(in+i*(layout==GateLayout::Mono?1:2),out+i*(layout==GateLayout::Stereo?2:1),n-i,layout,state,target,pole);
}
void pack(const float* a, const float* b, float* out, std::size_t n) {
    std::size_t i=0;
    for (; i+4<=n; i+=4) {
        const auto l=_mm_loadu_ps(a+i), r=_mm_loadu_ps(b+i);
        _mm_storeu_ps(out+2*i,_mm_unpacklo_ps(l,r)); _mm_storeu_ps(out+2*i+4,_mm_unpackhi_ps(l,r));
    }
    if (i<n) scalarStreams().pack(a+i,b+i,out+2*i,n-i);
}
void split(const float* in, float* left, float* right, std::size_t n) {
    std::size_t i=0;
    for (; i+4<=n; i+=4) {
        const auto a=_mm_loadu_ps(in+2*i), b=_mm_loadu_ps(in+2*i+4);
        _mm_storeu_ps(left+i,_mm_shuffle_ps(a,b,_MM_SHUFFLE(2,0,2,0)));
        _mm_storeu_ps(right+i,_mm_shuffle_ps(a,b,_MM_SHUFFLE(3,1,3,1)));
    }
    if (i<n) scalarStreams().split(in+2*i,left+i,right+i,n-i);
}
void mixAudio(const float* in, float* out, std::size_t n, float left, float right) {
    const Float pan(left,right,left,right,left,right,left,right);
    std::size_t i=0;
    for (;i+4<=n;i+=4) (Float::load_unaligned(out+2*i)+pan*Float::load_unaligned(in+2*i)).store_unaligned(out+2*i);
    if (i<n) scalarStreams().mixAudio(in+2*i,out+2*i,n-i,left,right);
}
void scale(float* data, std::size_t n, float gain) {
    std::size_t i=0;
    for (;i+lanes<=n;i+=lanes) (Float::load_unaligned(data+i)*gain).store_unaligned(data+i);
    if (i<n) scalarStreams().scale(data+i,n-i,gain);
}
void matrix(float* a,float* b,std::size_t n) {
    std::size_t i=0;
    for (;i+lanes<=n;i+=lanes) {
        const auto sum=Float::load_unaligned(a+i), diff=Float::load_unaligned(b+i);
        (sum+diff).store_unaligned(a+i); (sum-diff).store_unaligned(b+i);
    }
    if (i<n) scalarStreams().matrix(a+i,b+i,n-i);
}
void monitor(float* samples, std::size_t n, double origin, double step, std::size_t offset) {
    const auto times = _mm256_setr_pd(1,2,3,4);
    const auto base = _mm256_set1_pd(origin), delta = _mm256_set1_pd(step);
    const auto fourGains = [&](std::size_t index) {
        return _mm256_cvtpd_ps(_mm256_add_pd(base,_mm256_mul_pd(delta,_mm256_add_pd(times,_mm256_set1_pd(static_cast<double>(index))))));
    };
    std::size_t i = 0;
    for (; i+lanes<=n; i+=lanes) {
        Float gains(static_cast<float>(origin));
        if (step != 0) gains=Float(_mm256_insertf128_ps(_mm256_castps128_ps256(fourGains(offset+i)),fourGains(offset+i+4),1));
        const auto x=Float::load_unaligned(samples+i);
        xsimd::select(xsimd::isfinite(x),xsimd::clip(x*gains,Float(-1),Float(1)),Float(0)).store_unaligned(samples+i);
    }
    if (i<n) scalarStreams().monitor(samples+i,n-i,origin,step,offset+i);
}
double energy(const cf32* input, std::size_t n) {
    auto sum = _mm256_setzero_pd();
    std::size_t i=0;
    for (; i+lanes<=n; i+=lanes) {
        const __m256 p=xsimd::norm(Complex::load_unaligned(input+i));
        sum=_mm256_add_pd(sum,_mm256_cvtps_pd(_mm256_castps256_ps128(p)));
        sum=_mm256_add_pd(sum,_mm256_cvtps_pd(_mm256_extractf128_ps(p,1)));
    }
    alignas(32) double partial[4]; _mm256_store_pd(partial,sum);
    return partial[0]+partial[1]+partial[2]+partial[3]+(i<n ? scalarStreams().energy(input+i,n-i) : 0.0);
}
void wiener(const float* powers, const float* estimates, float* noise, float* prior, float* gains,
            std::size_t n, double strength, double floor, bool initialize) {
    using D = xsimd::batch<double,xsimd::avx2>;
    const auto load = [](const float* v) { return D(_mm256_cvtps_pd(_mm_loadu_ps(v))); };
    const auto store = [](float* to, D x) { _mm_storeu_ps(to,_mm256_cvtpd_ps(x)); };
    std::size_t i=0;
    for (;i+4<=n;i+=4) {
        const D power=xsimd::max(load(powers+i),D(1e-20)), estimate=load(estimates+i);
        const D old=initialize ? estimate : load(noise+i), previous=xsimd::max(old,D(1e-20));
        const D posterior=power/previous, presence=xsimd::clip((posterior-1.5)*0.25,D(0),D(1));
        store(noise+i,old+(0.10-0.085*presence)*((1.0-presence)*power+presence*estimate-old));
        const D snr=0.85*load(prior+i)/previous+0.15*xsimd::max(D(0),posterior-1.0);
        const D w=snr/(snr+1.0), wanted=xsimd::max(D(floor),1.0-strength*(1.0-w));
        const D gain=load(gains+i);
        store(gains+i,gain+xsimd::select(wanted>gain,D(0.80),D(0.35))*(wanted-gain));
        store(prior+i,w*w*power);
    }
    if (i<n) scalarStreams().wiener(powers+i,estimates+i,noise+i,prior+i,gains+i,n-i,strength,floor,initialize);
}
template <class Sample>
void window(const Sample* input, const float* weights, cf32* bins, std::size_t count) {
    std::size_t i = 0;
    for (; i + lanes <= count; i += lanes) {
        const auto w = Float::load_unaligned(weights + i);
        if constexpr (std::is_same_v<Sample, cf32>) (Complex::load_unaligned(input+i) * w).store_unaligned(bins+i);
        else Complex(Float::load_unaligned(input+i) * w, Float(0)).store_unaligned(bins+i);
    }
    if (i < count) {
        if constexpr (std::is_same_v<Sample, cf32>) scalarStreams().windowIq(input+i, weights+i, bins+i, count-i);
        else scalarStreams().windowReal(input+i, weights+i, bins+i, count-i);
    }
}
template <class Sample>
void overlap(const cf32* bins, const float* weights, Sample* output, std::size_t count, float scale) {
    std::size_t i = 0;
    for (; i + lanes <= count; i += lanes) {
        const auto w = Float::load_unaligned(weights+i) * scale;
        const auto z = Complex::load_unaligned(bins+i);
        if constexpr (std::is_same_v<Sample, cf32>)
            (Complex::load_unaligned(output+i) + xsimd::conj(z)*w).store_unaligned(output+i);
        else (Float::load_unaligned(output+i) + z.real()*w).store_unaligned(output+i);
    }
    if (i < count) {
        if constexpr (std::is_same_v<Sample, cf32>) scalarStreams().overlapIq(bins+i, weights+i, output+i, count-i, scale);
        else scalarStreams().overlapReal(bins+i, weights+i, output+i, count-i, scale);
    }
}
void addPower(const cf32* bins, float* power, std::size_t count, float scale) {
    std::size_t i = 0;
    for (; i + lanes <= count; i += lanes) {
        const auto p = xsimd::norm(Complex::load_unaligned(bins+i));
        (Float::load_unaligned(power+i) + p*scale).store_unaligned(power+i);
    }
    if (i < count) scalarStreams().addPower(bins+i, power+i, count-i, scale);
}
void audioPower(const float* input, float* power, std::size_t frames, unsigned channels) {
    std::size_t i = 0;
    if (channels == 1) {
        for (; i + lanes <= frames; i += lanes) {
            const auto v = Float::load_unaligned(input+i);
            (v*v).store_unaligned(power+i);
        }
    } else {
        for (; i + 4 <= frames; i += 4) {
            const auto a = _mm_loadu_ps(input+2*i), b = _mm_loadu_ps(input+2*i+4);
            _mm_storeu_ps(power+i, _mm_hadd_ps(_mm_mul_ps(a,a), _mm_mul_ps(b,b)));
        }
    }
    if (i < frames) scalarStreams().audioPower(input+i*channels, power+i, frames-i, channels);
}
void estimateNoise(const float* power, float* estimate, std::size_t bins, float factor) {
    std::size_t i = 0;
    for (; i < std::min<std::size_t>(12, bins); ++i) estimate[i] = localNoiseMedian(power, bins, i)*factor;
    // Sort the twenty neighbors of eight bins in parallel, skipping the central five bins.
    for (; i + lanes + 12 <= bins; i += lanes) {
        std::array<Float, 20> sorted;
        for (std::size_t j = 0; j < sorted.size(); ++j) {
            auto value = Float::load_unaligned(power + i - 12 + j + (j < 10 ? 0 : 5));
            for (std::size_t k = 0; k < j; ++k) {
                const auto old = sorted[k];
                sorted[k] = xsimd::min(old, value);
                value = xsimd::max(old, value);
            }
            sorted[j] = value;
        }
        (sorted[10]*factor).store_unaligned(estimate+i);
    }
    for (; i < bins; ++i) estimate[i] = localNoiseMedian(power, bins, i)*factor;
}
void conjugateGain(cf32* bins, const float* gains, std::size_t count) {
    std::size_t i = 0;
    for (; i + lanes <= count; i += lanes) {
        auto z = xsimd::conj(Complex::load_unaligned(bins+i));
        if (gains) z *= Float::load_unaligned(gains+i);
        z.store_unaligned(bins+i);
    }
    if (i < count) scalarStreams().conjugateGain(bins+i, gains ? gains+i : nullptr, count-i);
}
void spectralGate(cf32* bins, float* gains, std::size_t count, float threshold) {
    std::size_t i = 0;
    for (; i + lanes <= count; i += lanes) {
        const auto z = Complex::load_unaligned(bins+i);
        const auto p = xsimd::norm(z), old = Float::load_unaligned(gains+i);
        const auto target = 0.08f + 0.92f*p/(p+threshold);
        const auto gain = old + xsimd::select(target > old, Float(0.85f), Float(0.35f))*(target-old);
        gain.store_unaligned(gains+i);
        (xsimd::conj(z)*gain).store_unaligned(bins+i);
    }
    if (i < count) scalarStreams().spectralGate(bins+i, gains+i, count-i, threshold);
}
void fmReplica(cf32* band, std::size_t count, double& amplitude, double alpha, float strength) {
    const double pole = 1 - alpha;
    const auto coefficients = powers(pole);
    const auto smooth = [&](__m128 v) {
        const auto drive = _mm256_mul_pd(_mm256_set1_pd(alpha), _mm256_cvtps_pd(v));
        return _mm256_cvtpd_ps(recurrence(drive, pole, coefficients, amplitude));
    };
    std::size_t i = 0;
    for (; i + lanes <= count; i += lanes) {
        const auto z = Complex::load_unaligned(band+i);
        const __m256 envelope = xsimd::sqrt(xsimd::norm(z));
        const auto low = smooth(_mm256_castps256_ps128(envelope));
        const auto high = smooth(_mm256_extractf128_ps(envelope,1));
        const Float level(_mm256_insertf128_ps(_mm256_castps128_ps256(low), high, 1));
        const auto ratio = xsimd::min(Float(1.2f), level/xsimd::max(Float(envelope), Float(1e-12f)));
        (z * (strength*ratio)).store_unaligned(band+i);
    }
    if (i < count) scalarStreams().fmReplica(band+i, count-i, amplitude, alpha, strength);
}
void subtractRotated(const cf32* delayed, const cf32* replica, cf32* output, std::size_t count, cf32 phase) {
    std::size_t i = 0;
    for (; i + lanes <= count; i += lanes) {
        const auto difference = Complex::load_unaligned(delayed+i) - Complex::load_unaligned(replica+i);
        (difference*Complex(phase)).store_unaligned(output+i);
    }
    if (i < count) scalarStreams().subtractRotated(delayed+i, replica+i, output+i, count-i, phase);
}
void echoOutput(const cf32* h,const cf32* w,std::size_t n,cf32& out,float& energy) {
    Complex sum(cf32{}); Float norm(0); std::size_t i=0;
    for (;i+lanes<=n;i+=lanes) { const auto z=Complex::load_unaligned(h+i); sum+=Complex::load_unaligned(w+i)*z; norm+=xsimd::norm(z); }
    out+=cf32(xsimd::reduce_add(sum.real()),xsimd::reduce_add(sum.imag())); energy+=xsimd::reduce_add(norm);
    if (i<n) scalarStreams().echoOutput(h+i,w+i,n-i,out,energy);
}
void echoUpdate(const cf32* h,cf32* w,std::size_t n,cf32 delta) {
    Float norm(0); std::size_t i=0;
    for (;i+lanes<=n;i+=lanes) {
        const auto v=Complex::load_unaligned(w+i)*Float(0.999999f)+Complex(delta)*xsimd::conj(Complex::load_unaligned(h+i));
        v.store_unaligned(w+i); norm+=xsimd::norm(v);
    }
    float total=xsimd::reduce_add(norm);
    for (;i<n;++i) { w[i]=0.999999f*w[i]+delta*std::conj(h[i]); total+=std::norm(w[i]); }
    if (total>1) {
        const float scale=1/std::sqrt(total); i=0;
        for (;i+lanes<=n;i+=lanes) (Complex::load_unaligned(w+i)*Float(scale)).store_unaligned(w+i);
        for (;i<n;++i) w[i]*=scale;
    }
}
using D = xsimd::batch<double, xsimd::avx2>;

// Power is floored before range reduction. With 1/sqrt(2) <= m < sqrt(2),
// |t| <= 0.172 and truncating ln(m) = 2 atanh(t) after t^9 costs < 4e-9 dB.
// Keep double precision through both the averaging and the log conversion.
inline D toDb(D power) {
    const D p = xsimd::select(power < D(1e-30), D(1e-30), power);
    xsimd::batch<std::int64_t, xsimd::avx2> exponent;
    D m = xsimd::frexp(p, exponent);
    const auto low = m < D(std::numbers::sqrt2 / 2.);
    m = xsimd::select(low, m + m, m);
    const D e = xsimd::to_float(exponent) - xsimd::select(low, D(1.), D(0.));
    const D t = (m - D(1.)) / (m + D(1.));
    const D z = t * t;
    const D series = D(1.) + z * (D(1./3) + z * (D(1./5) + z * (D(1./7) + z * D(1./9))));
    const D db = e * D(10 * std::numbers::ln2 * std::numbers::log10e)
               + t * D(20 * std::numbers::log10e) * series;
    return xsimd::select(p < D(std::numeric_limits<double>::infinity()), db, p);
}

SpectrumPeak spectrumDb(const cf32* in, float* history, float* db, float* raw, std::size_t n,
                        double scale, float attack, float decay, bool smooth) {
    SpectrumPeak peak;
    std::size_t i=0;
    for (; i+4<=n; i+=4) {
        const float* iq = reinterpret_cast<const float*>(in+i);
        const auto a=_mm_loadu_ps(iq), b=_mm_loadu_ps(iq+4);
        const D re(_mm256_cvtps_pd(_mm_shuffle_ps(a,b,_MM_SHUFFLE(2,0,2,0))));
        const D im(_mm256_cvtps_pd(_mm_shuffle_ps(a,b,_MM_SHUFFLE(3,1,3,1))));
        const D power=(re*re+im*im)*D(scale);
        D avg=power;
        if (smooth) {
            const D old(_mm256_cvtps_pd(_mm_loadu_ps(history+i)));
            const D keep=xsimd::select(power >= old, D(attack), D(decay));
            avg=keep*old+(D(1.)-keep)*power;
        }
        _mm_storeu_ps(history+i, _mm256_cvtpd_ps(avg));
        const auto levels = _mm256_cvtpd_ps(toDb(avg));
        _mm_storeu_ps(db+i, levels);
        if (_mm_movemask_ps(_mm_cmpgt_ps(levels, _mm_set1_ps(peak.db))))
            for (unsigned j = 0; j < 4; ++j) peak.include(db[i + j], i + j);
        if (raw) _mm_storeu_ps(raw+i, _mm256_cvtpd_ps(toDb(power)));
    }
    if (i < n) {
        const auto tail = scalarStreams().spectrumDb(in+i, history+i, db+i, raw ? raw+i : nullptr, n-i, scale, attack, decay, smooth);
        peak.include(tail.db, i + tail.bin);
    }
    return peak;
}
void mergePeaks(float* held, const float* incoming, std::size_t n) {
    std::size_t i = 0;
    for (; i + lanes <= n; i += lanes) {
        const auto a = Float::load_unaligned(held + i);
        const auto b = Float::load_unaligned(incoming + i);
        const auto take = xsimd::isfinite(b) & (~xsimd::isfinite(a) | (b > a));
        xsimd::select(take, b, a).store_unaligned(held + i);
    }
    if (i < n) scalarStreams().mergePeaks(held + i, incoming + i, n - i);
}
} // namespace
const StreamKernels& avx2Streams() {
    static const StreamKernels kernels{mix,detect,fm,filter,gate,pack,split,mixAudio,scale,matrix,monitor,energy,wiener,window<cf32>, window<float>, overlap<cf32>, overlap<float>, addPower, audioPower,
        estimateNoise, conjugateGain, spectralGate, fmReplica, subtractRotated, echoOutput, echoUpdate, spectrumDb, mergePeaks};
    return kernels;
}
} // namespace sdrx::detail
