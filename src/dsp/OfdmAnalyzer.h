// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Types.h"
#include <span>
#include <vector>

namespace sdrx {
struct OfdmSettings {
    int useful=0, divisor=0;  // 0 searches the supported FFT sizes or CP ratios
    int lag=-1;              // -1 follows the detected CP lag, 0 measures power
    bool valid() const;
    bool operator==(const OfdmSettings&) const=default;
};
struct OfdmResult {
    int useful=0,prefix=0,first=0,symbols=0,lag=0;
    double rate=0,correlation=0,contrast=0,offsetHz=0,paprDb=0;
    double cyclicHz=0,cyclicDb=-300,cycleStep=0;
    std::vector<float> carriersDb;  // per-carrier mean power, FFT shifted
    std::vector<float> cyclicDbTrace; // max of positive and negative cycle frequency, normalized
    std::vector<cf32> grid;  // time-major by OFDM symbol, FFT shifted, CFO corrected
    bool locked() const {return useful>0;}
};
// Common cyclic-prefix layouts on a contiguous, complex IF. Frequency error
// is ambiguous modulo one subcarrier. No pilot or payload assumptions.
OfdmResult analyzeOfdm(std::span<const cf32> samples,double rate,OfdmSettings settings={});
} // namespace sdrx
