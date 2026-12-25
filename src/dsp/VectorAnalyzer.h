// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dsp/Constellation.h"
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sdrx {
enum class ReferenceFilter { None, RootRaisedCosine, RaisedCosine };
struct VectorSettings {
    VectorMode mode = VectorMode::Auto;
    double baud = 0;       // 0 = blind clock recovery
    bool equalize = false;
    ReferenceFilter filter = ReferenceFilter::None;
    double rolloff = .35;
    bool trackClock = false, trackPhase = false, burst = false;
    double gaussianBt = .3;
    bool valid() const;
    bool operator==(const VectorSettings&) const = default;
};

struct SymbolPoint {
    cf32 measured, ideal;
    unsigned code = 0;
    double sample=0, evmPercent=0, magnitudePercent=0, phaseDeg=0;
    double timingSamples=0, trackedPhaseDeg=0;
    double frequencyErrorHz=0; // signed discriminator residual for FSK and GMSK
};
struct VectorResult {
    enum class State { NoSignal, NoClock, Insufficient, Unlocked, Locked, NoBurst, InvalidSettings };
    State state = State::NoSignal;
    VectorMode mode = VectorMode::Auto;
    double baud = 0, offsetHz = 0, timing = 0, phaseDeg = 0;
    double evmPercent = 0, peakPercent = 0, merDb = 0, phaseRmsDeg = 0, magnitudeRmsPercent = 0;
    double rawEvmPercent = 0;
    bool equalized = false;
    bool iqValid=false;
    double iqGainDb=0, iqSkewDeg=0, clockPpm=0, deviationHz=0, frequencyErrorHz=0;
    double sampleRate=0;
    std::size_t begin=0,end=0; // detected burst or input, half-open sample interval
    int bursts=0;
    std::vector<cf32> constellation;
    std::vector<SymbolPoint> symbols; // normalized to the nominal constellation
    std::vector<cf32> eye; // 65 points per trace, 2 symbol periods, before equalization
    std::string bits; // Gray labels, MSB first, unresolved rotational ambiguity
};

// One contiguous complex baseband capture. The estimator does not require
// protocol framing, but decision-directed EVM cannot detect symbol slips.
VectorResult analyzeVector(std::span<const cf32> iq, double sampleRate, VectorSettings settings);

struct BitErrors {
    std::size_t bits=0, errors=0, frames=0, failed=0;
};
// Aligned known data only. Ignore any partial trailing frame for FER.
BitErrors compareBits(std::string_view received, std::string_view known, std::size_t frameBits);

struct VectorReference {
    enum class State { Invalid, TooShort, NoMatch, Ambiguous, Matched };
    State state=State::Invalid;
    std::size_t start=0, training=0;
    double correlation=0, phaseDeg=0, evmPercent=0, merDb=0;
    BitErrors errors;
    bool iqValid=false;
    double iqGainDb=0,iqSkewDeg=0;
};
// A complete known sequence must fit inside the capture. Its leading
// symbols locate and calibrate the burst. Only the payload is scored.
VectorReference matchReference(const VectorResult&,std::string_view known,
                               std::size_t training,std::size_t frameBits);

} // namespace sdrx
