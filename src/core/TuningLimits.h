#pragma once

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace sdrx {

inline constexpr double kMaxSourceSampleRate = 100'000'000.0;
inline constexpr double kOverviewSpanHz = 8'000'000.0;
inline constexpr double kMaxSpectrumZoom = 32.0;
inline constexpr double kMinSplitFraction=.15, kMaxSplitFraction=.85, kDefaultSplitFraction=.45;
inline constexpr double kSplitStep=.01;
inline constexpr int kBandwidthStepHz=100;

inline constexpr double maximumBandwidth(double rate) { return rate * 0.8; }

inline double minimumSpectrumZoom(double rate) { return rate / std::max(rate, kOverviewSpanHz); }

// A stored zero follows the widest view when the input rate changes.
inline double effectiveSpectrumZoom(double stored, double rate) {
    return std::clamp(stored, minimumSpectrumZoom(rate), kMaxSpectrumZoom);
}
inline double spectrumPanLimit(double rate, double zoom) {
    // The smaller of the IQ window and the viewport stays inside the larger one.
    return std::abs(rate - rate / zoom) * 0.5;
}

inline constexpr double minimumBandwidth(std::string_view mode,double rate=kMaxSourceSampleRate) {
    const double floor = mode=="CW" || mode=="RAW" || mode=="PLUGIN" || mode.starts_with("X-") ? 100.0 :
                         mode=="USB" || mode=="LSB" ? 500.0 : 1500.0;
    return std::min(floor,rate*.4);
}
inline constexpr double ifCenterShift(std::string_view mode, double bandwidth) {
    return mode == "USB" ? bandwidth * .5 : mode == "LSB" ? -bandwidth * .5 : 0.;
}

inline std::pair<double, double> tuningRange(double rate, double bandwidth, std::string_view mode) {
    const double edge = std::max(0.0, rate * 0.5 - 1.0);
    if (mode == "USB") return {-edge, std::max(-edge, edge - bandwidth)};
    if (mode == "LSB") return {std::min(edge, -edge + bandwidth), edge};
    const double limit = std::max(0.0, edge - bandwidth * 0.5);
    return {-limit, limit};
}

} // namespace sdrx
