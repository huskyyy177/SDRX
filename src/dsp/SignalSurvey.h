// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Types.h"
#include <span>
#include <vector>

namespace sdrx {
struct SurveyPeak {
    double hz=0, widthHz=0, peakDb=-300, snrDb=0, binHz=0;
    unsigned windows=0;
};

// Integrate across the sampled passband. The caller can also supply the live
// CA-CFAR detections, which are useful for intermittent narrow carriers.
std::vector<SurveyPeak> findSignals(std::span<const cf32> iq, double rate, double center,
                                    double minimumSnr, std::span<const SurveyPeak> cfar={});

struct Baseband {
    double rate=0;
    std::vector<cf32> samples;
    double firstSeconds=0;
};
enum class SnapshotEdges { SteadyState, FullWindow };
// Select a contiguous channel without folding adjacent channels into it.
// The rate floor allows a decoder to request its native minimum sample rate.
Baseband isolateSignal(std::span<const cf32> iq, double rate, double shift, double width,
                       double minimumRate=0,SnapshotEdges edges=SnapshotEdges::SteadyState);
} // namespace sdrx
