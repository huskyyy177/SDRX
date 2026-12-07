#pragma once

namespace sdrx {

enum class AirspyGainMode { Manual = 0, Linearity = 1, Sensitivity = 2 };
inline constexpr int kAirspyMaxGainIndex = 21;
inline constexpr double kSpyVerterMinRf = 1000.0;
inline constexpr double kSpyVerterMaxRf = 60.0e6;
inline constexpr double kSpyVerterMaxPpm = 200.0;

struct AirspySettings {
    AirspyGainMode gainMode = AirspyGainMode::Manual;
    int gainIndex = 10;
    bool spyVerter = false;
    double spyVerterPpm = 0.0;

    double displayShift() const { return -120.0e6 * (1.0 + spyVerterPpm * 1.0e-6); }
    bool supportsRf(double hz) const { return !spyVerter || (hz >= kSpyVerterMinRf && hz <= kSpyVerterMaxRf); }
};

} // namespace sdrx
