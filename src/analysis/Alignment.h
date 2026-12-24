// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "analysis/Measurements.h"
#include <optional>

namespace sdrx::audio {
struct DelayEstimate {
    double frames=0; // positive when the measured signal trails the reference
    double correlation=0;
    bool reliable=false;
};

// Linear, energy-normalized correlation on equal, contiguous observations.
// Ambiguous periodic peaks are rejected even if their magnitude is near one.
DelayEstimate estimateDelay(std::span<const Stereo> signal,std::span<const Stereo> reference,
                            Component component,unsigned sampleRate);

class Alignment {
public:
    void reset(double delay);
    bool push(Stereo& signal,Stereo& reference) noexcept;
private:
    std::vector<Stereo> integer_,common_;
    std::array<Stereo,62> history_{};
    std::array<float,31> taps_{};
    bool positive_=true;
    std::size_t pos_=0,head_=0,shared_=0,warmup_=0;
};
} // namespace sdrx::audio
