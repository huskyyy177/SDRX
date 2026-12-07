#pragma once

#include "core/Types.h"
#include "dsp/Simd.h"

#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sdrx {

// Complex oscillator / frequency shifter. Mixing multiplies by exp(-j*2*pi*f*t),
// so a positive frequency argument brings a carrier at +f down to DC.
class Nco {
public:
    Nco() = default;
    Nco(double sampleRate, double frequencyHz);

    void setFrequency(double sampleRate, double frequencyHz);
    double frequency() const { return frequency_; }
    void reset();

    void mix(const cf32* input, cf32* output, std::size_t count);
    void mixInPlace(cf32* data, std::size_t count);

private:
    double sampleRate_ = 1.0;
    double frequency_ = 0.0;
    std::complex<double> oscillator_{1.0, 0.0};
    std::complex<double> step_{1.0, 0.0};
    std::uint32_t sinceNormalize_ = 0;
};

class ComplexDecimator {
public:
    ComplexDecimator(std::vector<float> taps, unsigned decimation);

    void reset();
    void process(const cf32* input, std::size_t count, std::vector<cf32>& output);

    unsigned decimation() const { return decimation_; }
    const std::vector<float>& taps() const { return taps_; }

private:
    std::vector<float> taps_;
    std::vector<float> reversedTaps_;
    detail::ComplexDot dot_ = nullptr;
    unsigned decimation_ = 1;
    std::vector<cf32> delay_;
    std::size_t position_ = 0;
    unsigned phase_ = 0;
};

} // namespace sdrx
