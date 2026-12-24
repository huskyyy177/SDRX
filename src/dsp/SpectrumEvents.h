// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dsp/SpectrumEngine.h"
#include <vector>

namespace sdrx {
struct CfarSettings {
    unsigned training=20, guard=4, minHits=2; // per side, per side, per event
    double probability=1.e-5, holdSeconds=.25;
    bool valid() const;
};
struct SpectrumEvent {
    std::uint64_t id=0, first=0, last=0, observed=0, hits=0;
    std::int64_t utcMs=0; // arrival time of the first detection, not a GPS timestamp
    double rate=0, centerHz=0, peakHz=0, peakDb=-300, snrDb=0, widthHz=0, binHz=0;
    bool ended=false;
    double seconds() const { return rate ? (last-first)/rate : 0; }
};

// Single writer, before UI coalescing. The detector consumes the existing
// unsmoothed FFT by reference. Only compact detection records leave this class.
class SpectrumEvents {
public:
    explicit SpectrumEvents(CfarSettings options);
    void observe(const SpectrumFrame& frame,std::int64_t utcMs);
    void finish();
    std::vector<SpectrumEvent> drain();
    const std::vector<SpectrumEvent>& live() const { return events_; }
    const CfarSettings settings;
    std::uint64_t windows=0, dropped=0, excluded=0;
private:
    void retire(std::size_t index);
    std::vector<double> power_;
    std::vector<SpectrumEvent> events_,completed_;
    std::uint64_t lastEnd_=0, revision_=0, epoch_=0, nextId_=1;
    double center_=0, rate_=0, alpha_=0;
    WindowType window_{};
};
} // namespace sdrx
