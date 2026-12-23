#include "dsp/StreamKernels.h"
#include "dsp/Fft.h"
#include "dsp/DspUtil.h"
#include <algorithm>
#include <array>
#include <type_traits>
#include <cmath>

namespace sdrx::detail {
float localNoiseMedian(const float* power, std::size_t bins, std::size_t bin) {
    std::array<float, 20> neighbors;
    std::size_t count = 0;
    for (auto k = bin > 12 ? bin - 12 : 0; k < std::min(bins, bin + 13); ++k) {
        if (k + 2 < bin || k > bin + 2) neighbors[count++] = power[k];
    }
    if (!count) return power[bin];
    auto middle = neighbors.begin() + count / 2;
    std::nth_element(neighbors.begin(), middle, neighbors.begin() + count);
    return *middle;
}
namespace {
void mix(const cf32* in, cf32* out, std::size_t n, Oscillator& phase, Oscillator step) {
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = static_cast<cf32>(static_cast<Oscillator>(in[i]) * phase);
        phase *= step;
    }
}
void detect(const cf32* in, float* a, float* b, std::size_t n, Detector mode, float scale) {
    for (std::size_t i = 0; i < n; ++i) {
        if (mode == Detector::Iq) b[i] = in[i].imag() * scale;
        const float v = mode == Detector::Power ? std::norm(in[i]) :
                        mode == Detector::Envelope ? std::abs(in[i]) : in[i].real();
        a[i] = v * scale;
    }
}
void fm(const cf32* in, float* out, std::size_t n, cf32& previous, float gain) {
    for (std::size_t i = 0; i < n; ++i) {
        const auto z = in[i] * std::conj(previous);
        out[i] = z == cf32{} ? 0.0f : std::atan2(z.imag(), z.real()) * gain;
        previous = in[i];
    }
}
void filter(float* samples, std::size_t n, AudioState& s, double alpha, bool track, bool use, double pole) {
    for (std::size_t i = 0; i < n; ++i) {
        double x = samples[i];
        if (track) s.low += alpha * (x - s.low);
        if (use) x = s.low;
        s.dc = x - s.previousInput + pole * s.dc;
        s.previousInput = x;
        samples[i] = static_cast<float>(s.dc);
    }
}
void gate(const float* in, float* out, std::size_t frames, GateLayout layout, double& state, double target, double pole) {
    for (std::size_t i = 0; i < frames; ++i) {
        state = target + pole * (state - target);
        const auto g = static_cast<float>(state);
        if (layout == GateLayout::Stereo) { out[2*i] = in[2*i]*g; out[2*i+1] = in[2*i+1]*g; }
        else if (layout == GateLayout::Fold) out[i] = 0.5f * (in[2*i] + in[2*i+1]) * g;
        else out[i] = in[i]*g;
    }
}
void pack(const float* a, const float* b, float* out, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) { out[2*i] = a[i]; out[2*i+1] = b[i]; }
}
void split(const float* in, float* left, float* right, std::size_t n) {
    for (std::size_t i=0; i<n; ++i) { left[i]=in[2*i]; right[i]=in[2*i+1]; }
}
void mixAudio(const float* in, float* out, std::size_t n, float left, float right) {
    for (std::size_t i=0; i<n; ++i) { out[2*i]+=left*in[2*i]; out[2*i+1]+=right*in[2*i+1]; }
}
void scale(float* data, std::size_t n, float gain) {
    for (std::size_t i=0; i<n; ++i) data[i]*=gain;
}
void matrix(float* a, float* b, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) { const float sum = a[i]; a[i] += b[i]; b[i] = sum - b[i]; }
}
void monitor(float* samples, std::size_t n, double origin, double step, std::size_t offset) {
    for (std::size_t i = 0; i < n; ++i) {
        const float gain = static_cast<float>(origin + (offset+i+1) * step);
        samples[i] = std::isfinite(samples[i]) ? std::clamp(samples[i] * gain, -1.0f, 1.0f) : 0.0f;
    }
}
double energy(const cf32* input, std::size_t n) {
    double sum=0;
    for (std::size_t i=0; i<n; ++i) sum+=std::norm(input[i]);
    return sum;
}
void wiener(const float* powers, const float* estimates, float* noise, float* prior, float* gains,
            std::size_t n, double strength, double floor, bool initialize) {
    for (std::size_t k=0; k<n; ++k) {
        const double power = std::max(double(powers[k]), 1e-20);
        if (initialize) noise[k] = estimates[k];
        const double previousNoise = std::max(double(noise[k]), 1e-20);
        const double posterior = power / previousNoise;
        // During a likely signal, track the local background slowly. Otherwise
        // follow this bin's noise, including stationary coloured interference.
        const double presence = std::clamp((posterior - 1.5) / 4.0, 0.0, 1.0);
        noise[k] += float((0.10 - 0.085 * presence) *
            ((1.0 - presence) * power + presence * estimates[k] - noise[k]));
        const double snr = 0.85 * prior[k] / previousNoise + 0.15 * std::max(0.0, posterior - 1.0);
        const double wiener = snr / (snr + 1.0);
        const double wanted = std::max(floor, 1.0 - strength * (1.0 - wiener));
        gains[k] += float((wanted > gains[k] ? 0.80 : 0.35) * (wanted - gains[k]));
        prior[k] = float(wiener * wiener * power);
    }
}
template <class Sample>
void window(const Sample* input, const float* weights, cf32* bins, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) bins[i] = input[i] * weights[i];
}
template <class Sample>
void overlap(const cf32* bins, const float* weights, Sample* output, std::size_t count, float scale) {
    for (std::size_t i = 0; i < count; ++i) {
        if constexpr (std::is_same_v<Sample, cf32>) output[i] += std::conj(bins[i]) * (weights[i] * scale);
        else output[i] += bins[i].real() * (weights[i] * scale);
    }
}
void addPower(const cf32* bins, float* power, std::size_t count, float scale) {
    for (std::size_t i = 0; i < count; ++i) power[i] += std::norm(bins[i]) * scale;
}
void audioPower(const float* input, float* power, std::size_t frames, unsigned channels) {
    for (std::size_t i = 0; i < frames; ++i) {
        const float left = input[i * channels], right = channels == 2 ? input[i * channels + 1] : 0.f;
        power[i] = left * left + right * right;
    }
}
void estimateNoise(const float* power, float* estimate, std::size_t bins, float factor) {
    for (std::size_t i = 0; i < bins; ++i) estimate[i] = localNoiseMedian(power, bins, i) * factor;
}
void conjugateGain(cf32* bins, const float* gains, std::size_t count) {
    if (gains) for (std::size_t i = 0; i < count; ++i) bins[i] = std::conj(bins[i]) * gains[i];
    else for (std::size_t i = 0; i < count; ++i) bins[i] = std::conj(bins[i]);
}
void spectralGate(cf32* bins, float* gains, std::size_t count, float threshold) {
    for (std::size_t i = 0; i < count; ++i) {
        const float power = std::norm(bins[i]);
        const float target = 0.08f + 0.92f * power / (power + threshold);
        gains[i] += (target > gains[i] ? 0.85f : 0.35f) * (target - gains[i]);
        bins[i] = std::conj(bins[i]) * gains[i];
    }
}
void fmReplica(cf32* band, std::size_t count, double& amplitude, double alpha, float strength) {
    for (std::size_t i = 0; i < count; ++i) {
        const float envelope = std::abs(band[i]);
        amplitude += alpha * (envelope - amplitude);
        band[i] *= strength * std::min(1.2f, static_cast<float>(amplitude) / std::max(envelope, 1e-12f));
    }
}
void subtractRotated(const cf32* delayed, const cf32* replica, cf32* output, std::size_t count, cf32 phase) {
    for (std::size_t i = 0; i < count; ++i) output[i] = (delayed[i] - replica[i]) * phase;
}
void echoOutput(const cf32* history, const cf32* weights, std::size_t n, cf32& out, float& energy) {
    for (std::size_t i = 0; i < n; ++i) { out += weights[i] * history[i]; energy += std::norm(history[i]); }
}
void echoUpdate(const cf32* history, cf32* weights, std::size_t n, cf32 delta) {
    float norm = 0;
    for (std::size_t i = 0; i < n; ++i) {
        weights[i] = 0.999999f * weights[i] + delta * std::conj(history[i]);
        norm += std::norm(weights[i]);
    }
    if (norm > 1) { const float scale = 1/std::sqrt(norm); for (std::size_t i=0; i<n; ++i) weights[i] *= scale; }
}
SpectrumPeak spectrumDb(const cf32* in, float* history, float* db, float* raw, std::size_t n,
                        double scale, float attack, float decay, bool smooth) {
    SpectrumPeak peak;
    for (std::size_t i=0; i<n; ++i) {
        const double re=in[i].real(), im=in[i].imag(), power=(re*re+im*im)*scale;
        const double keep = smooth ? (power >= history[i] ? attack : decay) : 0.;
        const double avg = smooth ? keep*history[i] + (1.-keep)*power : power;
        history[i] = float(avg);
        db[i] = float(powerToDb(avg));
        peak.include(db[i], i);
        if (raw) raw[i] = float(powerToDb(power));
    }
    return peak;
}
void mergePeaks(float* held, const float* incoming, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i)
        if (std::isfinite(incoming[i]) && (!std::isfinite(held[i]) || incoming[i] > held[i]))
            held[i] = incoming[i];
}
}
const StreamKernels& scalarStreams() {
    static const StreamKernels kernels{mix, detect, fm, filter, gate, pack, split, mixAudio, scale, matrix, monitor, energy, wiener, window<cf32>, window<float>, overlap<cf32>, overlap<float>, addPower, audioPower,
        estimateNoise, conjugateGain, spectralGate, fmReplica, subtractRotated, echoOutput, echoUpdate, spectrumDb, mergePeaks};
    return kernels;
}
const StreamKernels& streamKernels() {
#ifdef SDRX_SCALAR_ONLY
    return scalarStreams();
#else
    static const auto& kernels = cpuHasAvx2() ? avx2Streams() : scalarStreams();
    return kernels;
#endif
}
} // namespace sdrx::detail
