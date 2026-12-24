#pragma once

#include "analysis/AudioStream.h"

namespace sdrx::audio {

enum class FilterMode { Off, LowPass, HighPass, BandPass, Notch };
struct FilterSettings {
    FilterMode mode = FilterMode::Off;
    double highpassHz = 180.;
    double lowpassHz = 3300.;
    double notchHz = 1000.;
    double widthHz = 100.;
    bool operator==(const FilterSettings&) const = default;
};

// Monitor-independent analysis filter. Stereo and reference signals never
// share delay state. The reference remains untouched for a direct H1 estimate.
class MeasurementFilter {
public:
    explicit MeasurementFilter(const FilterSettings& settings, double sampleRate=48000);
    void reset();
    Stereo process(Stereo x) noexcept;
private:
    struct Biquad {
        double b0=1,b1=0,b2=0,a1=0,a2=0;
        struct State { double z1=0,z2=0; };
        State left, right;
        float run(float x, State& state) const noexcept;
    };
    Biquad filters_[2];
    unsigned count_=0;
};

} // namespace sdrx::audio
