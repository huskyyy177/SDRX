#include "dsp/SignalConditioner.h"
#include "dsp/StreamKernels.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sdrx {
namespace {
double finiteOr(double value, double fallback) {
    return std::isfinite(value) ? value : fallback;
}
}

IqNoiseBlanker::IqNoiseBlanker(double sampleRate) { configure(sampleRate); }

void IqNoiseBlanker::configure(double sampleRate, double threshold, double pulseUs, double windowMs) {
    sampleRate = std::clamp(finiteOr(sampleRate, 240000.0), 1000.0, 100.0e6);
    threshold = std::clamp(finiteOr(threshold, 8.0), 1.01, 32.0);
    pulseUs = std::clamp(finiteOr(pulseUs, 12.0), 1.0, 500.0);
    windowMs = std::clamp(finiteOr(windowMs, 2.0), 1.0, 250.0);
    if (sampleRate == sampleRate_ && threshold == threshold_ && pulseUs == pulseUs_ && windowMs == windowMs_) return;
    if (sampleRate != sampleRate_) reset();
    sampleRate_ = sampleRate;
    threshold_ = threshold;
    pulseUs_ = pulseUs;
    windowMs_ = windowMs;
    thresholdSquared_ = threshold * threshold;
    averageAlpha_ = -std::expm1(-1.0 / (sampleRate * windowMs * 1e-3));
    maximumBlank_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(sampleRate * pulseUs * 1e-6)));
}

void IqNoiseBlanker::reset() {
    averagePower_ = 0.0;
    lastClean_ = {};
    consecutiveBlank_ = 0;
    blankedSamples_ = 0;
    initialized_ = false;
}

bool IqNoiseBlanker::shouldBlank(double power) {
    if (!std::isfinite(power)) {
        ++blankedSamples_;
        return true;
    }
    if (!initialized_) {
        averagePower_ = std::max(power, 1e-20);
        initialized_ = true;
    }
    const bool impulse = power > thresholdSquared_ * std::max(averagePower_, 1e-20);
    if (impulse && consecutiveBlank_ < maximumBlank_) {
        ++consecutiveBlank_;
        ++blankedSamples_;
        return true;
    }
    if (impulse) {
        // A persistent level change must pass after the maximum blanking width.
        averagePower_ = std::max(power, 1e-20);
    } else {
        const double clipped = std::min(power, std::max(averagePower_, 1e-20) * 4.0);
        averagePower_ += averageAlpha_ * (clipped - averagePower_);
    }
    consecutiveBlank_ = 0;
    return false;
}

void IqNoiseBlanker::process(cf32* samples, std::size_t count) {
    std::array<float, 256> powers;
    while (count) {
        const auto n = std::min(count, powers.size());
        detail::streamKernels().detect(samples, powers.data(), nullptr, n, detail::Detector::Power, 1);
        for (std::size_t i=0; i<n; ++i) {
            if (shouldBlank(powers[i])) samples[i] = lastClean_;
            else lastClean_ = samples[i];
        }
        samples += n;
        count -= n;
    }
}

void IqNoiseBlanker::processAudio(float* samples, std::size_t frames, unsigned channels) {
    std::array<float, 256> powers;
    const auto measure = detail::streamKernels().audioPower;
    while (frames) {
        const auto n = std::min(frames, powers.size());
        measure(samples, powers.data(), n, channels);
        for (std::size_t i = 0; i < n; ++i) {
            auto* frame = samples + i*channels;
            if (shouldBlank(powers[i])) {
                frame[0] = lastClean_.real();
                if (channels == 2) frame[1] = lastClean_.imag();
            } else lastClean_ = {frame[0], channels == 2 ? frame[1] : 0.0f};
        }
        samples += n*channels;
        frames -= n;
    }
}

AudioConditioner::AudioConditioner(double sampleRate) : sampleRate_(sampleRate) {
    if (!std::isfinite(sampleRate_) || sampleRate_ < 1000.0)
        throw std::invalid_argument("Audio conditioner rate must be finite and at least 1 kHz");
    for (std::size_t i = 0; i < kFftSize; ++i) {
        // Periodic square-root Hann: paired analysis/synthesis windows at
        // 50% overlap sum to one, including the beginning of the stream.
        window_[i] = static_cast<float>(std::sin(kPi * static_cast<double>(i) / kFftSize));
    }
    updateNotch();
    attack_ = static_cast<float>(-std::expm1(-1.0 / (sampleRate_ * 0.003)));
    release_ = static_cast<float>(-std::expm1(-1.0 / (sampleRate_ * 0.5)));
    reset();
}

void AudioConditioner::configure(const SignalConditionerParams& params) {
    SignalConditionerParams next = params;
    next.noiseReductionStrength = std::clamp(finiteOr(next.noiseReductionStrength, 0.5), 0.0, 1.0);
    next.notchHz = std::clamp(finiteOr(next.notchHz, 1000.0), 50.0, std::min(15000.0, sampleRate_ * 0.45));
    next.notchWidthHz = std::clamp(finiteOr(next.notchWidthHz, 100.0), 10.0, std::min(2000.0, sampleRate_ * 0.45));
    const bool switched = next.noiseReduction != params_.noiseReduction;
    const bool resetNotch = next.notchEnabled != params_.notchEnabled ||
        next.notchHz != params_.notchHz || next.notchWidthHz != params_.notchWidthHz;
    if (next.impulseBlanker != params_.impulseBlanker) audioBlanker_.reset();
    if (next.impulseBlanker) audioBlanker_.configure(sampleRate_, std::pow(10.0, finiteOr(next.impulseThresholdDb, 16.0) / 20.0),
        next.impulsePulseUs, next.impulseWindowMs);
    const double maxCutoff = std::min(20000.0, sampleRate_ * 0.49);
    next.highpassHz = std::clamp(finiteOr(next.highpassHz, 180.0), 20.0, maxCutoff - 1.0);
    next.lowpassHz = std::clamp(finiteOr(next.lowpassHz, 3300.0), next.highpassHz + 1.0, maxCutoff);
    if (next.audioFilter != params_.audioFilter || next.highpassHz != params_.highpassHz || next.lowpassHz != params_.lowpassHz) {
        filterDc_ = {};
        filterLow_ = {};
        // Prewarp the two one-pole sections so their -3 dB corners also
        // track the selected frequencies near the top of the audio band.
        const auto coefficient = [this](double hz) {
            const double g = std::tan(kPi * hz / sampleRate_);
            return static_cast<float>(g / (1.0 + g));
        };
        highAlpha_ = coefficient(next.highpassHz);
        lowAlpha_ = coefficient(next.lowpassHz);
    }
    if (next.agc != params_.agc || !next.agcHang) hangRemaining_ = 0;
    if (next.agc != params_.agc) gain_ = 1.0f;
    if (next.agcThresholdDb != params_.agcThresholdDb || agcFloor_ == 0.0f)
        agcFloor_ = static_cast<float>(std::pow(10.0, std::clamp(finiteOr(next.agcThresholdDb, -50.0), -100.0, 0.0) / 20.0));
    if (next.agcDecayMs != params_.agcDecayMs)
        release_ = static_cast<float>(-std::expm1(-1000.0 / (sampleRate_ * std::clamp(finiteOr(next.agcDecayMs, 500.0), 20.0, 5000.0))));
    params_ = next;
    if (switched) {
        if (!started_) {
            resetSpectrum();
            wet_=next.noiseReduction ? 1.f : 0.f;prime_=0;
        } else if (next.noiseReduction && !wet_) {
            // Play the undelayed signal until the first valid delayed frame.
            // This must not reset the notch, AGC, filters or their gain history.
            resetSpectrum();prime_=kFftSize;
        } else if (!next.noiseReduction) prime_=0;
    }
    if (resetNotch) {
        updateNotch();
        notchZ1_ = notchZ2_ = {};
    }
}

void AudioConditioner::resetSpectrum() {
    for (auto& data : input_) data.fill(0.0f);
    for (auto& data : overlap_) data.fill(0.0f);
    powers_.fill(0.0f);
    noise_.fill(0.0f);
    gains_.fill(1.0f);
    priorCleanPower_.fill(0.0f);
    cursor_ = 0;
    hopCount_ = 0;
    noiseInitialized_ = false;
}
void AudioConditioner::reset() {
    resetSpectrum();
    started_=false;prime_=0;wet_=params_.noiseReduction ? 1.f : 0.f;
    notchZ1_=notchZ2_={};
    audioBlanker_.reset();
    filterDc_ = {};
    filterLow_ = {};
    envelope_ = 0.0f;
    gain_ = 1.0f;
    hangRemaining_ = 0;
}

double AudioConditioner::levelDb() const {
    return 20.0 * std::log10(std::max(envelope_, 1e-9f));
}

void AudioConditioner::updateNotch() {
    // RBJ Audio EQ Cookbook notch. Mapping the requested digital -3 dB
    // bandwidth directly to alpha avoids the high-frequency warping of
    // the narrow-band approximation Q = center frequency / bandwidth.
    // Reference: https://www.w3.org/TR/audio-eq-cookbook/
    const double omega = kTwoPi * params_.notchHz / sampleRate_;
    const double alpha = std::tan(kPi * params_.notchWidthHz / sampleRate_);
    const double a0 = 1.0 + alpha;
    b0_ = 1.0 / a0;
    b1_ = -2.0 * std::cos(omega) / a0;
    b2_ = b0_;
    a1_ = b1_;
    a2_ = (1.0 - alpha) / a0;
}

void AudioConditioner::process(float* samples, std::size_t frames, unsigned channels, float* beforeAgc) {
    if (channels < 1 || channels > 2)
        throw std::invalid_argument("Audio conditioner supports mono or stereo interleaved samples");
    if (channels != channels_) {
        channels_ = channels;
        reset();
    }
    if (frames) started_=true;
    if (params_.impulseBlanker) audioBlanker_.processAudio(samples, frames, channels_);
    for (std::size_t i = 0; i < frames; ++i) {
        auto* frame = samples + i*channels_;
        const bool spectral=params_.noiseReduction || wet_>0;
        if (prime_) --prime_;
        else if (spectral) wet_=std::clamp(wet_+(params_.noiseReduction ? 1.f : -1.f)/kHopSize,0.f,1.f);
        auto input = [&](unsigned c) {
            float value = std::isfinite(frame[c]) ? frame[c] : 0.0f;
            if (spectral) {
                input_[c][cursor_] = value;
                value = wet_==1.f ? overlap_[c][cursor_] : std::lerp(value,overlap_[c][cursor_],wet_);
                overlap_[c][cursor_] = 0.0f;
            }
            return value;
        };
        detail::ChannelPair value(input(0), channels_ == 2 ? input(1) : 0);
        if (params_.notchEnabled) {
            const auto y = value*b0_ + notchZ1_;
            notchZ1_ = value*b1_ - y*a1_ + notchZ2_;
            notchZ2_ = value*b2_ - y*a2_;
            value = y;
        }
        if (params_.audioFilter) {
            const auto lowpass = [](detail::ChannelPair x, double alpha, detail::ChannelPair& state) {
                const auto delta = (x-state)*alpha;
                const auto low = state+delta;
                state = low+delta;
                return low;
            };
            value = value - lowpass(value, highAlpha_, filterDc_);
            value = lowpass(value, lowAlpha_, filterLow_);
        }
        if (beforeAgc) {
            beforeAgc[i*channels_] = static_cast<float>(value.first());
            if (channels_ == 2) beforeAgc[i*channels_+1] = static_cast<float>(value.second());
        }
        const float magnitude = static_cast<float>(std::max(std::abs(value.first()), std::abs(value.second())));
        if (magnitude > envelope_) {
            envelope_ += attack_ * (magnitude - envelope_);
            if (params_.agc && params_.agcHang) hangRemaining_ = static_cast<std::size_t>(sampleRate_ * 0.25);
        } else if (hangRemaining_) {
            --hangRemaining_;
        } else {
            envelope_ += release_ * (magnitude - envelope_);
        }
        if (params_.agc) {
            const float target = std::clamp(0.125f / std::max(envelope_, agcFloor_), 0.05f, 32.0f);
            gain_ += attack_ * (target - gain_);
            value = value * gain_;
        }
        frame[0] = static_cast<float>(value.first());
        if (channels_ == 2) frame[1] = static_cast<float>(value.second());
        if (spectral) {
            cursor_ = (cursor_ + 1) % kFftSize;
            if (++hopCount_ == kHopSize) {
                processSpectrum();
                hopCount_ = 0;
            }
        }
    }
}

void AudioConditioner::processSpectrum() {
    const auto& kernels = detail::streamKernels();
    const auto first = kFftSize - cursor_;
    powers_.fill(0.0f);
    for (unsigned c = 0; c < channels_; ++c) {
        auto* bins = bins_[c].data();
        for (std::size_t i=0; i<first; ++i) time_[i] = input_[c][cursor_+i] * window_[i];
        for (std::size_t i=0; i<cursor_; ++i) time_[first+i] = input_[c][i] * window_[first+i];
        fft_.forward(time_.data(), bins);
        kernels.addPower(bins, powers_.data(), kBins, 1.0f/channels_);
    }
    const double strength = params_.noiseReductionStrength;
    const double floor = std::pow(10.0, -22.0 * strength / 20.0);
    // Correct the median of one exponential periodogram, or two averaged stereo periodograms.
    kernels.estimateNoise(powers_.data(), estimates_.data(), kBins, channels_ == 1 ? 1.442695f : 1.191649f);
    kernels.wiener(powers_.data(), estimates_.data(), noise_.data(), priorCleanPower_.data(),
                   gains_.data(), kBins, strength, floor, !noiseInitialized_);
    noiseInitialized_ = true;
    for (unsigned c = 0; c < channels_; ++c) {
        auto* bins = bins_[c].data();
        for (std::size_t i=0; i<kBins; ++i) bins[i] *= gains_[i];
        fft_.inverse(bins, time_.data());
        for (std::size_t i=0; i<first; ++i) overlap_[c][cursor_+i] += time_[i] * window_[i];
        for (std::size_t i=0; i<cursor_; ++i) overlap_[c][i] += time_[first+i] * window_[first+i];
    }
}

} // namespace sdrx
