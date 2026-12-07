#pragma once

#include "core/Types.h"
#include "dsp/StreamKernels.h"
#include "dsp/ChannelPair.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace sdrx {

// Blind correction assumes the received complex signal has equal I/Q powers
// and zero I/Q correlation over time. Keep it optional: intentional asymmetric
// baseband signals (for example a carrier exactly at DC) need not satisfy that
// assumption. The slow covariance estimator does not follow individual symbols.
class IqCorrection {
public:
    void reset() {
        dc_ = power_ = {};
        cross_ = 0.0;
        gainI_ = gainQ_ = 1.0;
        leakage_ = 0.0;
        samplesSeen_ = untilUpdate_ = 0;
    }

    void process(cf32* samples, std::size_t count, double sampleRate, bool correct, bool invert, bool removeDc = false) {
        if (!samples || count == 0) return;
        const double rate = std::isfinite(sampleRate) && sampleRate > 0.0 ? sampleRate : 240000.0;
        if (rate != rate_ || correct != enabled_ || removeDc != dcOnly_) {
            rate_ = rate;
            enabled_ = correct; dcOnly_ = removeDc;
            dcAlpha_ = -std::expm1(-1.0 / (rate * 0.05));
            momentAlpha_ = -std::expm1(-1.0 / (rate * 0.25));
            updateInterval_ = static_cast<std::size_t>(std::max(1.0, std::round(rate * 0.001)));
            warmupSamples_ = static_cast<std::size_t>(std::max(1.0, std::round(rate * 0.05)));
            coefficientAlpha_ = -std::expm1(-static_cast<double>(updateInterval_) / (rate * 0.05));
            reset();
        }
        if (!correct && !removeDc) {
            if (invert) detail::streamKernels().conjugateGain(samples, nullptr, count);
            return;
        }

        for (std::size_t n = 0; n < count; ++n) {
            const double rawI = samples[n].real(), rawQ = samples[n].imag();
            if (!std::isfinite(rawI) || !std::isfinite(rawQ)) {
                samples[n] = {};
                continue;
            }
            const detail::ChannelPair raw(rawI,rawQ);
            dc_ = detail::smoothPair(raw,dc_,dcAlpha_);
            const auto centered = raw-dc_;
            const double i=centered.first(), q=centered.second();
            if (!correct) {
                samples[n] = {static_cast<float>(i), static_cast<float>(invert ? -q : q)};
                continue;
            }
            power_ = detail::smoothPair(centered*centered,power_,momentAlpha_);
            cross_ += momentAlpha_ * (i * q - cross_);
            if (samplesSeen_ < warmupSamples_) ++samplesSeen_;
            if (untilUpdate_ == 0) {
                updateCoefficients();
                untilUpdate_ = updateInterval_;
            }
            --untilUpdate_;
            const float correctedI = static_cast<float>(i * gainI_);
            const float correctedQ = static_cast<float>((q - leakage_ * i) * gainQ_);
            samples[n] = {correctedI, invert ? -correctedQ : correctedQ};
        }
    }

private:
    void updateCoefficients() {
        // Do not learn an unbounded correction from silence or a nearly real
        // signal. Keep the last estimate until both quadratures are observable.
        const double powerI_ = power_.first(), powerQ_ = power_.second();
        if (samplesSeen_ < warmupSamples_ || powerI_ <= 1e-18 || powerQ_ <= 1e-18) return;
        const double rho = cross_ / std::sqrt(powerI_ * powerQ_);
        if (!std::isfinite(rho) || std::abs(rho) >= 0.95) return;
        const double total = (powerI_ + powerQ_) * 0.5;
        const double residualQ = powerQ_ - cross_ * cross_ / powerI_;
        if (residualQ <= total * 0.01) return;
        // Gram-Schmidt removes phase leakage; equal-power scaling retains the
        // incoming average power rather than choosing either ADC as a reference.
        const double targetI = std::clamp(std::sqrt(total / powerI_), 0.25, 4.0);
        const double targetQ = std::clamp(std::sqrt(total / residualQ), 0.25, 4.0);
        const double targetLeakage = std::clamp(cross_ / powerI_, -2.0, 2.0);
        gainI_ += coefficientAlpha_ * (targetI - gainI_);
        gainQ_ += coefficientAlpha_ * (targetQ - gainQ_);
        leakage_ += coefficientAlpha_ * (targetLeakage - leakage_);
    }

    double rate_ = 0.0;
    bool enabled_ = false, dcOnly_ = false;
    double dcAlpha_ = 0.0, momentAlpha_ = 0.0, coefficientAlpha_ = 0.0;
    detail::ChannelPair dc_, power_;
    double cross_ = 0.0;
    double gainI_ = 1.0, gainQ_ = 1.0, leakage_ = 0.0;
    std::size_t samplesSeen_ = 0, untilUpdate_ = 0, updateInterval_ = 1, warmupSamples_ = 1;
};

} // namespace sdrx
