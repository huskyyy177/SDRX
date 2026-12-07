#pragma once

#include "dsp/StreamKernels.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace sdrx {
// Blind, normalized constant-modulus equalizer for channelized FM. Keeping the
// direct path fixed prevents convergence to the all-zero solution. Adapt only
// delayed taps and cap their energy to limit noise gain during deep fades.
class FmMultipathEqualizer {
public:
    void reset() { *this = {}; }
    void process(cf32* samples, std::size_t count) {
        const auto& kernels = detail::streamKernels();
        for (std::size_t n = 0; n < count; ++n) {
            const cf32 input = samples[n];
            const float power = std::norm(input);
            if (!std::isfinite(power)) { reset(); samples[n] = {}; continue; }
            if (average_ == 0) average_ = power;
            average_ += 0.002f * (power - average_);
            cf32 output = input;
            float energy = power;
            kernels.echoOutput(history_.data()+cursor_, weights_.data(), taps, output, energy);
            if (energy > 1e-12f && average_ > 1e-12f) {
                const float error = std::clamp(1.0f - std::norm(output) / average_, -2.0f, 1.0f);
                const cf32 delta = (0.035f * error / energy) * output;
                kernels.echoUpdate(history_.data()+cursor_, weights_.data(), taps, delta);
            }
            cursor_ = (cursor_ + taps - 1) % taps;
            history_[cursor_] = history_[cursor_ + taps] = input;
            samples[n] = output;
        }
    }
private:
    static constexpr unsigned taps = 16;
    std::array<cf32, 2 * taps> history_{};
    std::array<cf32, taps> weights_{};
    unsigned cursor_ = 0;
    float average_ = 0;
};
} // namespace sdrx
