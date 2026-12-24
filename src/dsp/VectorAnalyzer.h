// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Types.h"
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sdrx {
enum class VectorMode { Auto, Bpsk, Qpsk, Psk8, Qam16, Qam64 };
struct VectorSettings {
    VectorMode mode = VectorMode::Auto;
    double baud = 0;       // 0 = blind clock recovery
    bool equalize = false; // five symbol-spaced taps, trained on the first half
    bool operator==(const VectorSettings&) const = default;
};

struct SymbolPoint {
    cf32 measured, ideal;
    unsigned code = 0;
};
struct VectorResult {
    enum class State { NoSignal, NoClock, Insufficient, Unlocked, Locked };
    State state = State::NoSignal;
    VectorMode mode = VectorMode::Auto;
    double baud = 0, offsetHz = 0, timing = 0, phaseDeg = 0;
    double evmPercent = 0, peakPercent = 0, merDb = 0, phaseRmsDeg = 0, magnitudeRmsPercent = 0;
    double rawEvmPercent = 0;
    bool equalized = false;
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
};
// A complete known sequence must fit inside the capture. Its leading
// symbols locate and calibrate the burst. Only the payload is scored.
VectorReference matchReference(const VectorResult&,std::string_view known,
                               std::size_t training,std::size_t frameBits);

} // namespace sdrx
