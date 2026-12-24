// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dsp/SpectrumEngine.h"
#include <array>
#include <mutex>

namespace sdrx {

// Each observation owns only the part of its FFT interval that has not
// previously contributed. All counters below have units of input samples.
struct DensitySettings {
    double channelHz=0, widthHz=0, thresholdDb=-50, maskDbHz=-80, persistenceSeconds=3;
    double adjacentSpacingHz=0, adjacentWidthHz=0; // zero follows the main bandwidth
    bool operator==(const DensitySettings&) const = default;
};
struct DensitySnapshot {
    static constexpr int columns=256, rows=100;
    static constexpr double bottom=-180, top=20;
    std::array<float,columns*rows> density{};
    double center=0, rate=0, enbw=0, powerDb=-200, peakPsd=-200;
    double lowerDb=-200, upperDb=-200;
    double meanPower=0, meanLower=0, meanUpper=0; // linear, weighted by new samples
    bool lowerValid=false,upperValid=false;
    std::array<std::uint64_t,241> distribution{};
    std::uint64_t first=0,end=0,observed=0,busy=0,aboveMask=0,windows=0;
    double quantile(double fraction) const;
    double coverage() const {return end>first ? double(observed)/(end-first) : 0;}
};
class SpectrumDensity {
public:
    explicit SpectrumDensity(DensitySettings options):settings(options) {}
    const DensitySettings settings;
    void observe(const SpectrumFrame& frame); // single producer, before coalescing
    DensitySnapshot snapshot() const { std::lock_guard lock(mutex_);return data_; }
private:
    mutable std::mutex mutex_;
    DensitySnapshot data_;
    std::uint64_t epoch_=0,revision_=0;
    std::size_t size_=0;
    WindowType window_{};
};
} // namespace sdrx
