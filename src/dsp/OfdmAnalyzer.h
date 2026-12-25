// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "dsp/Constellation.h"
#include "dsp/SpectralCorrelation.h"
#include <span>
#include <string>
#include <vector>

namespace sdrx {
struct OfdmPilot {
    int bin=0; // signed bin, relative to the desired DC
    cf32 reference{1,0}; // repeats on every symbol
    bool operator==(const OfdmPilot&) const=default;
};
struct OfdmSettings {
    int useful=0, divisor=0;  // 0 searches the supported FFT sizes or CP ratios
    int lag=-1;              // -1 follows the detected CP lag, 0 measures power
    VectorMode modulation=VectorMode::Auto; // Auto = no pilot assumptions
    std::vector<OfdmPilot> pilots;
    int searchBins=8;
    ScfSettings scf{0,1};    // disabled for callers needing only the CP estimator
    std::string polarity;    // optional repeating +/- signs from the first complete symbol
    bool valid() const;
    bool operator==(const OfdmSettings&) const=default;
};
struct OfdmTracking {
    enum class State { Off, Insufficient, NoMatch, Ambiguous, Tracked };
    enum Kind : unsigned char { Outside, Null, Pilot, Data };
    State state=State::Off;
    int integerOffset=0, dataCount=0;
    double score=0, runnerUp=0, totalHz=0, evmPercent=0;
    std::vector<double> phaseDeg;  // measured common phase on each OFDM symbol
    std::vector<cf32> channel;     // complex gain on the integer-corrected grid
    std::vector<Kind> kinds;
    std::vector<float> evm;        // percent by data bin, -1 elsewhere
    std::vector<cf32> equalized;   // time-major, corrected bin order
    bool valid() const {return state==State::Tracked;}
};
struct OfdmResult {
    int useful=0,prefix=0,first=0,symbols=0,lag=0;
    double rate=0,correlation=0,contrast=0,offsetHz=0,paprDb=0;
    double cyclicHz=0,cyclicDb=-300,cycleStep=0;
    std::vector<float> carriersDb;  // per-carrier mean power, FFT shifted
    std::vector<float> cyclicDbTrace; // max of positive and negative cycle frequency, normalized
    std::vector<cf32> grid;  // time-major by OFDM symbol, FFT shifted, CFO corrected
    OfdmTracking tracking;
    SpectralCorrelation scf;
    bool locked() const {return useful>0;}
};
// Without a reference, frequency error is ambiguous modulo one subcarrier.
// The optional fixed pilot map resolves it only if there is one clear match.
OfdmResult analyzeOfdm(std::span<const cf32> samples,double rate,OfdmSettings settings={});
} // namespace sdrx
