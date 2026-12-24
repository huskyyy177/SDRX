// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Types.h"
#include <span>
#include <vector>

namespace sdrx::measurement {
struct LineFit {
    double hz=0;
    std::complex<double> amplitude{};
    double levelDb() const;
};
struct Intermodulation {
    enum class State { Off, Resolution, Clipped, Missing, Measured };
    State state=State::Off;
    LineFit first,second,lower,upper;
    double lowerDbc=0,upperDbc=0,imdPercent=0;
};
struct Carrier {
    LineFit tone;
    double fraction=0;  // fraction of window-weighted power in the line
    std::vector<float> ssb; // small phase modulation L(f), dBc/Hz, starts at bin 4
};
// Frequencies are signed for complex baseband, positive for real PCM.
// Nominal tones must be separated from other lines, DC and band edges.
Intermodulation twoTones(std::span<const float> x,double rate,double a,double b,bool clipped);
Intermodulation twoTones(std::span<const cf32> x,double rate,double a,double b);
Carrier carrier(std::span<const cf32> x,double rate,double nominalHz,double spanHz);
} // namespace sdrx::measurement
