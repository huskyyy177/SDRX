#pragma once

#include "core/Types.h"
#include "dsp/Fft.h"

#include <array>
#include <cstddef>

namespace sdrx {

enum class SignalKind { Unknown, Am, Fm, Cw, Fsk2, Bpsk, Qpsk, Psk8, Qam16 };
const char* signalKindName(SignalKind kind);

// Experimental feature summary, not a calibrated probability or a decoder.
// Cw means a stable carrier-like signal; this cannot establish Morse content.
struct SignalEstimate {
    SignalKind kind = SignalKind::Unknown;
    double confidence = 0.0;
    double occupiedBandwidthHz = 0.0;
    double amplitudeVariation = 0.0;
    double frequencyVariationHz = 0.0;
    bool ready = false;
};

// Feed selected, filtered channel IQ before the audio BFO/demodulator. Use on
// one DSP thread and publish estimate() through the caller's snapshot lock.
// Reset on a tuning/filter change; configure also resets, even at the same rate.
// At most four 4096-point analyses per second; memory is independent of rate.
class SignalClassifier {
public:
    explicit SignalClassifier(double sampleRate = 48000.0);
    void configure(double sampleRate);
    void reset();
    void process(const cf32* input, std::size_t count);
    SignalEstimate estimate() const { return estimate_; }

private:
    static constexpr std::size_t kSize = 4096;
    void analyze();

    double sampleRate_ = 48000.0;
    std::size_t hop_ = 12000;
    std::size_t fill_ = 0;
    std::size_t skip_ = 0;
    Fft fft_{kSize};
    std::array<cf32, kSize> samples_{};
    std::array<cf32, kSize> spectrum_{};
    std::array<double, kSize> magnitudes_{};
    std::array<double, kSize> frequencies_{};
    std::array<double, kSize> powers_{};
    std::array<float, kSize> window_{};
    SignalEstimate estimate_;
};

} // namespace sdrx
