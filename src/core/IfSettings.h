#pragma once
#include "core/Types.h"
#include <array>
#include <cstddef>

namespace sdrx {
struct IfNotch {
    double frequencyHz = 0.0; // VFO-relative, or absolute RF when tracking is off.
    double widthHz = 300.0;
    double depthDb = 60.0;
    bool operator==(const IfNotch&) const = default;
};
struct IfSettings {
    static constexpr std::size_t maxNotches = 8;
    bool notchEnabled = false, track = true, asymmetric = true, showNotches = false;
    std::array<IfNotch, maxNotches> notches{};
    std::size_t notchCount = 0;
    bool passbandEnabled = false;
    double lowHz = -3000.0, highHz = 3000.0;
    bool nrEnabled = false;
    double nrThresholdDb = -65.0;
    bool blankerEnabled = false;
    double blankerDb = 10.0, pulseUs = 38.0, windowMs = 50.0;
    bool amEnabled = false, removeCarrier = true, amAuto = false;
    double amCarrierHz = 0.0, amBandwidthHz = 12000.0, amIfHz = 0.0, amCorrectionDeg = 0.0;
    bool fmEnabled = false;
    double fmCarrierHz = 0.0, fmBandwidthHz = 96000.0, fmIfHz = 0.0, fmSensitivity = 90.0;
    bool enabled() const { return passbandEnabled || notchEnabled || nrEnabled || blankerEnabled || amEnabled || fmEnabled; }
    bool operator==(const IfSettings&) const = default;
};
// Shared limits for editable controls, saved profiles and malformed input.
struct IfFlag { const char* key; bool IfSettings::*member; };
inline constexpr IfFlag ifFlags[] = {
    {"notch_enabled", &IfSettings::notchEnabled}, {"track", &IfSettings::track}, {"asymmetric", &IfSettings::asymmetric},
    {"show_notches", &IfSettings::showNotches},
    {"passband_enabled", &IfSettings::passbandEnabled}, {"nr_enabled", &IfSettings::nrEnabled},
    {"blanker_enabled", &IfSettings::blankerEnabled}, {"am_enabled", &IfSettings::amEnabled},
    {"remove_carrier", &IfSettings::removeCarrier}, {"am_auto", &IfSettings::amAuto}, {"fm_enabled", &IfSettings::fmEnabled}
};
struct IfNumber { const char* key; double IfSettings::*member; double low, high; };
inline constexpr IfNumber ifNumbers[] = {
    {"low_hz", &IfSettings::lowHz, -50e6, 50e6}, {"high_hz", &IfSettings::highHz, -50e6, 50e6},
    {"nr_threshold_db", &IfSettings::nrThresholdDb, -140, 0}, {"blanker_db", &IfSettings::blankerDb, 1, 30},
    {"pulse_us", &IfSettings::pulseUs, 1, 500}, {"window_ms", &IfSettings::windowMs, 1, 250},
    {"am_carrier_hz", &IfSettings::amCarrierHz, -50e6, 50e6}, {"am_bandwidth_hz", &IfSettings::amBandwidthHz, 20, 2e6},
    {"am_if_hz", &IfSettings::amIfHz, -50e6, 50e6}, {"am_correction_deg", &IfSettings::amCorrectionDeg, -90, 90},
    {"fm_carrier_hz", &IfSettings::fmCarrierHz, -50e6, 50e6}, {"fm_bandwidth_hz", &IfSettings::fmBandwidthHz, 20, 2e6},
    {"fm_if_hz", &IfSettings::fmIfHz, -50e6, 50e6}, {"fm_sensitivity", &IfSettings::fmSensitivity, 0, 100}
};
} // namespace sdrx
