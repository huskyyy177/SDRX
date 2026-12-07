#pragma once

#include "core/Types.h"
#include "dsp/ChannelPair.h"
#include <algorithm>
#include <cmath>

namespace sdrx {

// A second-order carrier PLL and synchronous AM detector. The phase detector
// uses a low-passed carrier in the rotating frame, so selective carrier fading
// does not turn negative modulation peaks into 180-degree phase corrections.
// Anti-fading additionally compensates slow level changes with bounded gain;
// it is not an equalizer and cannot reconstruct a completely lost sideband.
class AmSyncDemodulator {
public:
    void configure(double sampleRate) {
        rate_ = sampleRate;
        constexpr double tau = 6.2831853071795864769;
        const double w = tau * 15.0 / rate_;
        const double denominator = 1.0 + 2.0 * std::sqrt(0.5) * w + w * w;
        alpha_ = 4.0 * std::sqrt(0.5) * w / denominator;
        beta_ = 4.0 * w * w / denominator;
        carrierAlpha_ = 1.0 - std::exp(-tau * 180.0 / rate_);
        levelAlpha_ = 1.0 - std::exp(-1.0 / (rate_ * 0.1));
        gainAlpha_ = 1.0 - std::exp(-1.0 / (rate_ * 0.05));
        referenceAlpha_ = 1.0 - std::exp(-1.0 / (rate_ * 8.0));
        maximumFrequency_ = tau * std::min(1500.0, rate_ * 0.1) / rate_;
        reset();
    }

    void reset() {
        phase_ = frequency_ = elapsed_ = missingSeconds_ = 0.0;
        carrier_ = {};
        carrierReference_ = level_ = gainReference_ = 0.0;
        gain_ = 1.0;
        gainInitialized_ = false;
    }

    float process(cf32 sample, bool antiFading, bool stickyLock) {
        constexpr double tau = 6.2831853071795864769;
        const double cosine = std::cos(phase_), sine = std::sin(phase_);
        const detail::ChannelPair iBasis(cosine, -sine), qBasis(sine, cosine);
        const auto rotated = iBasis * sample.real() + qBasis * sample.imag();
        carrier_ = detail::smoothPair(rotated, carrier_, carrierAlpha_);
        const double magnitude = std::hypot(carrier_.first(), carrier_.second());
        // A slowly decaying peak reference detects a short dropout without
        // interpreting ordinary modulation troughs as loss of the carrier.
        carrierReference_ = std::max(magnitude, carrierReference_ * (1.0 - referenceAlpha_));
        const bool present = magnitude > std::max(1.0e-8, carrierReference_ * 0.04);
        elapsed_ += 1.0 / rate_;
        missingSeconds_ = present ? 0.0 : missingSeconds_ + 1.0 / rate_;
        double correction = 0.0;
        if (present) {
            const double error = std::atan2(carrier_.second(), carrier_.first());
            frequency_ = std::clamp(frequency_ + beta_ * error, -maximumFrequency_, maximumFrequency_);
            correction = alpha_ * error;
        } else if (elapsed_ > 0.08 && missingSeconds_ > (stickyLock ? 0.5 : 0.012)) {
            frequency_ = 0.0;
        }
        // During a sticky hold, advance phase at the last known frequency.
        phase_ += frequency_ + correction;
        if (phase_ > tau * 0.5) phase_ -= tau;
        if (phase_ < -tau * 0.5) phase_ += tau;

        if (present) {
            level_ += levelAlpha_ * (magnitude - level_);
            if (!gainInitialized_ && elapsed_ > 0.2 && level_ > 1.0e-8) {
                gainReference_ = level_;
                gainInitialized_ = true;
            }
            if (gainInitialized_) gainReference_ += referenceAlpha_ * (level_ - gainReference_);
        }
        double targetGain = 1.0;
        if (antiFading && gainInitialized_)
            targetGain = present ? std::clamp(gainReference_ / std::max(level_, 1.0e-8), 0.25, 4.0) : gain_;
        gain_ += gainAlpha_ * (targetGain - gain_);
        return static_cast<float>(rotated.first() * gain_);
    }

    double frequencyHz() const { return frequency_ * rate_ / 6.2831853071795864769; }
    double gain() const { return gain_; }

private:
    double rate_ = 48000.0;
    double alpha_ = 0.0, beta_ = 0.0, carrierAlpha_ = 0.0;
    double levelAlpha_ = 0.0, gainAlpha_ = 0.0, referenceAlpha_ = 0.0;
    double maximumFrequency_ = 0.0;
    double phase_ = 0.0, frequency_ = 0.0, elapsed_ = 0.0, missingSeconds_ = 0.0;
    detail::ChannelPair carrier_;
    double carrierReference_ = 0.0;
    double level_ = 0.0, gainReference_ = 0.0, gain_ = 1.0;
    bool gainInitialized_ = false;
};

} // namespace sdrx
