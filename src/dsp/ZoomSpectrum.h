// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dsp/Fft.h"
#include "dsp/Fir.h"
#include "analysis/ToneFit.h"
#include <span>
#include <optional>

namespace sdrx {

enum class Detector { Peak, Sample, Rms, Average };
enum class ZoomMeasurement { Spectrum, Carrier, TwoTone, Noise };
struct ZoomSettings {
    double offsetHz = 0, spanHz = 2000, rbwHz = 5, vbwHz = 0;
    Detector detector = Detector::Peak;
    ZoomMeasurement measurement=ZoomMeasurement::Spectrum;
    bool operator==(const ZoomSettings&) const = default;
    bool samePassband(const ZoomSettings& other) const noexcept {
        return offsetHz==other.offsetHz && spanHz==other.spanHz && rbwHz==other.rbwHz;
    }
    bool valid() const noexcept;
};

struct ZoomPlan {
    double rate = 0;
    unsigned factor = 1;
    std::size_t size = 0;
    double binHz() const { return size ? rate / double(size) : 0; }
    double rbwHz() const { return size ? 1.5 * rate / (size-1) : 0; } // symmetric Hann ENBW
    bool operator==(const ZoomPlan&) const = default;
};

// A continuous, complex DDC on the existing VFO IF. No sample-rate change
// upstream. The analysis window never includes a filter startup transient.
class ZoomDdc {
public:
    static ZoomPlan plan(double rate, double shift, const ZoomSettings&);
    ZoomDdc(double rate, double shift, const ZoomSettings&);
    ZoomPlan parameters() const { return plan_; }
    std::span<const cf32> process(std::span<const cf32>);
private:
    ZoomPlan plan_;
    Nco mixer_;
    std::vector<ComplexDecimator> stages_;
    std::vector<cf32> scratch_[2];
    std::size_t warmup_ = 0;
};

struct ZoomTrace {
    double firstHz = 0, lastHz = 0, peakHz = 0, peakDb = -300;
    double videoHz = 0;
    measurement::Carrier carrier;
    measurement::Intermodulation intermod;
    std::optional<double> densityDbHz;
    std::vector<float> db; // full resolution, for export
    std::vector<float> display(std::size_t columns, Detector detector) const;
};

// The reader keeps a plan and smooths linear power using sample time.
// A new route, discontinuity or change of parameters starts a fresh estimate.
class ZoomSpectrum {
public:
    ZoomTrace measure(std::span<const cf32> samples, double rate, std::uint64_t end,
                      const ZoomSettings& settings);
    void reset() { last_ = 0; }
private:
    std::optional<Fft> fft_;
    std::vector<float> window_;
    std::vector<double> video_;
    double scale_ = 1, rate_ = 0, lastVideoHz_ = 0;
    ZoomSettings settings_;
    std::uint64_t last_ = 0;
};

} // namespace sdrx
