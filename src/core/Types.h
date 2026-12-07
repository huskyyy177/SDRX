#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>

namespace sdrx {

inline constexpr int kMinDisplayFftSize = 1024;
inline constexpr int kMaxFftSize = 1 << 22;
inline constexpr double kMaxFftOverlapPercent = 95.0;
inline constexpr int kMaxDisplayRefreshRate = 120;

using cf32 = std::complex<float>;

struct IqProcessing {
    bool correction = false;
    bool invertSpectrum = false;
    bool removeDc = false; // Standalone DC removal, independent of IQ balancing.
};

inline constexpr double kPi = 3.14159265358979323846264338327950288;
inline constexpr double kTwoPi = 2.0 * kPi;
inline constexpr double kAudioSampleRate = 48000.0;
inline constexpr int kMaxConverterShiftHz = 2'000'000'000;
inline constexpr double kMaxReceiveFrequencyHz = 9'999'999'999.0;

inline constexpr bool validReceiveFrequency(double hz) {
    return hz >= 1.0 && hz <= kMaxReceiveFrequencyHz;
}

} // namespace sdrx
