#pragma once

#include "dsp/StreamKernels.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace sdrx {

// Five-millisecond ramps keep listening-volume and mute changes continuous.
// This stage follows the recording tap and every audio processor.
class MonitorGain {
public:
    explicit MonitorGain(double sampleRate = 48000.0)
        : rampSamples_(std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(sampleRate * 0.005)))) {}

    void setTarget(float gain) {
        gain = std::isfinite(gain) ? std::clamp(gain, 0.0f, 1.5f) : 0.0f;
        if (gain == target_) return;
        target_ = gain;
        remaining_ = rampSamples_;
        origin_ = current_;
        step_ = (target_ - current_) / static_cast<float>(remaining_);
    }

    void process(float* audio, std::size_t count) {
        const auto ramp = std::min(count, remaining_);
        const auto processGain = detail::streamKernels().monitor;
        if (ramp) {
            const auto offset = rampSamples_ - remaining_;
            const bool ends = ramp == remaining_;
            processGain(audio, ramp - (ends ? 1 : 0), origin_, step_, offset);
            remaining_ -= ramp;
            current_ = ends ? target_ : origin_ + (offset+ramp)*step_;
            if (ends) processGain(audio+ramp-1, 1, target_, 0, 0);
        }
        if (ramp < count) processGain(audio+ramp, count-ramp, current_, 0.0, 0);
    }

private:
    std::size_t rampSamples_;
    std::size_t remaining_ = 0;
    double current_ = 0.0, origin_ = 0.0;
    float target_ = 0.0f;
    double step_ = 0.0f;
};

} // namespace sdrx
