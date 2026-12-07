#include "dsp/IfProcessor.h"
#include "dsp/DspUtil.h"
#include "dsp/StreamKernels.h"
#include <algorithm>
#include <cmath>

namespace sdrx {
void IfProcessor::Rejector::process(cf32* data, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        const detail::ChannelPair in(data[i]);
        response = (in - previous.multiplyComplex(zero))*gain + response.multiplyComplex(pole);
        previous = in;
        data[i] = (in + (response - in)*wet).iq();
    }
}

IfProcessor::SpectralGate::SpectralGate(double thresholdDb) {
    double sum = 0.0;
    for (std::size_t i = 0; i < size; ++i) {
        window[i] = static_cast<float>(std::sin(kPi * i / size)); // square-root periodic Hann
        sum += window[i];
    }
    threshold = static_cast<float>(sum * sum * std::pow(10.0, thresholdDb / 10.0));
    gain.fill(1.0f);
}
void IfProcessor::SpectralGate::process(cf32* data, std::size_t count) {
    const auto& kernels = detail::streamKernels();
    constexpr auto hop = size / 2;
    while (count) {
        const auto n = std::min(count, hop - cursor % hop);
        std::copy_n(data, n, input.data()+cursor);
        std::copy_n(output.data()+cursor, n, data);
        std::fill_n(output.data()+cursor, n, cf32{});
        cursor = (cursor+n) % size;
        count -= n;
        data += n;
        if (cursor % hop) continue;
        const auto first = size - cursor;
        kernels.windowIq(input.data()+cursor, window.data(), work.data(), first);
        kernels.windowIq(input.data(), window.data()+first, work.data()+first, cursor);
        fft.forward(work.data());
        kernels.spectralGate(work.data(), gain.data(), size, threshold);
        fft.forward(work.data());
        kernels.overlapIq(work.data(), window.data(), output.data()+cursor, first, 1.f/size);
        kernels.overlapIq(work.data()+first, window.data()+first, output.data(), cursor, 1.f/size);
    }
}

IfProcessor::Canceller::Canceller(const IfSettings& s, double rate, double center, double width, CochannelMode m, std::size_t taps)
    : mode(m), filter(designLowpass(taps, std::min(0.48, width / (2 * rate))), 1),
      down(rate, center), up(rate, -center), delay(taps / 2),
      phaseCorrection(std::polar(1.0f, static_cast<float>(s.amCorrectionDeg * kPi / 180.0))),
      delayPhase(std::polar(1.0f, static_cast<float>(-kTwoPi * center * delay.size() / rate))),
      carrierAlpha(static_cast<float>(-std::expm1(-kTwoPi * (s.amAuto ? 180.0 : 8.0) / rate))),
      amplitudeAlpha(static_cast<float>(-std::expm1(-1.0 / (rate * 0.015)))),
      strength(static_cast<float>(s.fmSensitivity / 100.0)), removeCarrier(s.removeCarrier), autoTune(s.amAuto) {}

void IfProcessor::Canceller::process(cf32* data, std::size_t count) {
    mixed.resize(count);
    down.mix(data, mixed.data(), count);
    filter.process(mixed.data(), count, band);
    const auto& kernels = detail::streamKernels();
    if (mode == CochannelMode::Fm) {
        kernels.fmReplica(band.data(), count, amplitude, amplitudeAlpha, strength);
    } else {
        for (auto& sample : band) {
            const detail::ChannelPair z(sample);
            carrier = detail::smoothPair(z, carrier, carrierAlpha);
            auto axis = carrier;
            if (autoTune) {
                // Compensate the phase lag of the one-pole estimator on a drifting carrier.
                drift = detail::smoothPair(carrier.multiplyComplex(previousCarrier.conjugate()), drift, amplitudeAlpha);
                previousCarrier = carrier;
                const double magnitude = std::sqrt(drift.dot(drift));
                if (magnitude > 1e-16)
                    axis = axis.multiplyComplex(detail::ChannelPair(1, 0) - drift.conjugate()*((1-carrierAlpha)/magnitude));
            }
            const double level = std::max(std::sqrt(axis.dot(axis)), 1e-15);
            axis = axis.multiplyComplex(phaseCorrection) * (1.0/level);
            const auto envelope = removeCarrier ? z : z - carrier;
            sample = (axis * envelope.dot(axis)).iq();
        }
    }
    // Apply the FIR group delay on the dry path, preserving its history across blocks.
    for (std::size_t i = 0; i < count;) {
        const auto n = std::min(count-i, delay.size()-position);
        kernels.subtractRotated(delay.data()+position, band.data()+i, data+i, n, delayPhase);
        std::copy_n(mixed.data()+i, n, delay.data()+position);
        position = (position+n) % delay.size();
        i += n;
    }
    up.mixInPlace(data, count);
}

void IfProcessor::reset() {
    rate_ = 0.0;
    blanker_.reset();
    notches_.clear();
    gate_.reset();
    passFilter_.reset();
    emptyPassband_ = false;
    canceller_.reset();
}
void IfProcessor::configure(const IfSettings& s, double rate, double tunedHz, double shift, CochannelMode mode) {
    if (rate == rate_ && tunedHz == tunedHz_ && shift == sidebandShift_ && mode == mode_ && s == settings_) return;
    reset();
    rate_ = rate;
    tunedHz_ = tunedHz;
    sidebandShift_ = shift;
    mode_ = mode;
    settings_ = s;
    if (s.blankerEnabled) blanker_.configure(rate, std::pow(10.0, s.blankerDb / 20), s.pulseUs, s.windowMs);
    if (s.passbandEnabled) {
        const double low = std::max(-rate * 0.5, s.lowHz - shift);
        const double high = std::min(rate * 0.5, s.highHz - shift);
        emptyPassband_ = high <= low;
        if (!emptyPassband_) {
            const double center = (high + low) * 0.5;
            passDown_.setFrequency(rate, center); passDown_.reset();
            passUp_.setFrequency(rate, -center); passUp_.reset();
            const auto taps = static_cast<std::size_t>(std::clamp(12 * rate / (high-low), 31.0, 1023.0)) | 1;
            passFilter_ = std::make_unique<ComplexDecimator>(designLowpass(taps, std::min(0.499, (high-low)/(2*rate))), 1);
        }
    }
    if (s.nrEnabled) gate_ = std::make_unique<SpectralGate>(s.nrThresholdDb);
    if (s.notchEnabled) {
        for (std::size_t i = 0; i < std::min(s.notchCount, s.maxNotches); ++i) {
            const auto& spec = s.notches[i];
            const double f = spec.frequencyHz - (s.track ? 0.0 : tunedHz);
            const auto add = [&](double hz) {
                hz -= shift;
                if (std::abs(hz) >= rate / 2) return;
                const auto zero = std::polar(1.0, kTwoPi * hz / rate);
                const double r = std::exp(-kPi * spec.widthHz / rate);
                notches_.push_back({detail::ChannelPair(zero), detail::ChannelPair(zero * r), {}, {}, (1 + r) / 2, 1 - std::pow(10.0, -spec.depthDb / 20)});
            };
            add(f);
            if (!s.asymmetric && f != 0.0) add(-f);
        }
    }
    if ((mode == CochannelMode::Am && s.amEnabled) || (mode == CochannelMode::Fm && s.fmEnabled)) {
        const bool am = mode == CochannelMode::Am;
        const double center = (am ? s.amCarrierHz + s.amIfHz : s.fmCarrierHz + s.fmIfHz) - shift;
        const double width = am ? s.amBandwidthHz : s.fmBandwidthHz;
        if (std::abs(center) < rate / 2 && width > 0) {
            const auto taps = static_cast<std::size_t>(std::clamp(4.0 * rate / width, 31.0, 255.0)) | 1;
            canceller_ = std::make_unique<Canceller>(s, rate, center, width, mode, taps);
        }
    }
}
void IfProcessor::process(cf32* data, std::size_t count) {
    if (settings_.blankerEnabled) blanker_.process(data, count);
    if (emptyPassband_) { std::fill_n(data, count, cf32{}); return; }
    if (passFilter_) {
        passDown_.mixInPlace(data, count);
        passFilter_->process(data, count, passOutput_);
        passUp_.mix(passOutput_.data(), data, count);
    }
    for (auto& notch : notches_) notch.process(data, count);
    if (canceller_) canceller_->process(data, count);
    if (gate_) gate_->process(data, count);
}
} // namespace sdrx
