#include "dsp/Fir.h"
#include "dsp/StreamKernels.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sdrx {

Nco::Nco(double sampleRate, double frequencyHz) {
    setFrequency(sampleRate, frequencyHz);
    reset();
}

void Nco::setFrequency(double sampleRate, double frequencyHz) {
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0 || !std::isfinite(frequencyHz)) {
        throw std::invalid_argument("Nco rate and frequency must be finite, with a positive rate");
    }
    sampleRate_ = sampleRate;
    frequency_ = frequencyHz;
    const double angle = -kTwoPi * frequencyHz / sampleRate;
    step_ = std::complex<double>(std::cos(angle), std::sin(angle));
}

void Nco::reset() {
    oscillator_ = std::complex<double>(1.0, 0.0);
    sinceNormalize_ = 0;
}

void Nco::mix(const cf32* input, cf32* output, std::size_t count) {
    const auto mixBlock = detail::streamKernels().mix;
    while (count) {
        const auto n = std::min<std::size_t>(count, 4096 - sinceNormalize_);
        mixBlock(input, output, n, oscillator_, step_);
        input += n;
        output += n;
        count -= n;
        sinceNormalize_ += static_cast<std::uint32_t>(n);
        if (sinceNormalize_ == 4096) {
            oscillator_ /= std::abs(oscillator_);
            sinceNormalize_ = 0;
        }
    }
}

void Nco::mixInPlace(cf32* data, std::size_t count) { mix(data, data, count); }

ComplexDecimator::ComplexDecimator(std::vector<float> taps, unsigned decimation)
    : taps_(std::move(taps)), decimation_(std::max(1u, decimation)) {
    if (taps_.empty()) {
        throw std::invalid_argument("ComplexDecimator needs at least one tap");
    }
    // Mirrored history gives every output a contiguous FIR window. Keeping
    // the wrap branch outside the tap loop also permits vectorization.
    delay_.assign(taps_.size() * 2, cf32{});
    reversedTaps_.assign(taps_.rbegin(), taps_.rend());
    dot_ = detail::firKernels().complex;
}

void ComplexDecimator::reset() {
    std::fill(delay_.begin(), delay_.end(), cf32{});
    position_ = 0;
    phase_ = 0;
}

void ComplexDecimator::process(const cf32* input, std::size_t count, std::vector<cf32>& output) {
    output.clear();
    output.reserve(count / decimation_ + 2);
    const std::size_t length = taps_.size();

    for (std::size_t i = 0; i < count; ++i) {
        delay_[position_] = input[i];
        delay_[position_ + length] = input[i];
        if (++position_ == length) {
            position_ = 0;
        }

        if (phase_ == 0) {
            const cf32* window = delay_.data() + position_;
            output.push_back(dot_(reversedTaps_.data(), window, length));
        }

        if (++phase_ >= decimation_) {
            phase_ = 0;
        }
    }
}

} // namespace sdrx
