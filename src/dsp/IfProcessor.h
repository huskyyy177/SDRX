#pragma once
#include "core/IfSettings.h"
#include "dsp/Fir.h"
#include "dsp/SignalConditioner.h"
#include <memory>

namespace sdrx {
enum class CochannelMode { None, Am, Fm };
// All offsets exposed to the operator are relative to the tuned carrier, even in SSB.
class IfProcessor {
public:
    void configure(const IfSettings& settings, double rate, double tunedHz, double sidebandShift, CochannelMode mode);
    void process(cf32* data, std::size_t count);
    void reset();
private:
    struct Rejector {
        detail::ChannelPair zero, pole, previous{}, response{};
        double gain, wet;
        void process(cf32* data, std::size_t count);
    };
    struct SpectralGate {
        static constexpr std::size_t size = 512;
        Fft fft{size};
        std::array<float, size> window{}, gain{};
        std::array<cf32, size> input{}, output{}, work{};
        std::size_t cursor = 0;
        float threshold;
        explicit SpectralGate(double thresholdDb);
        void process(cf32* data, std::size_t count);
    };
    struct Canceller {
        CochannelMode mode;
        ComplexDecimator filter;
        Nco down, up;
        std::vector<cf32> mixed, band, delay;
        std::size_t position = 0;
        detail::ChannelPair phaseCorrection, carrier{}, previousCarrier{}, drift{};
        cf32 delayPhase;
        float carrierAlpha, amplitudeAlpha, strength;
        double amplitude = 0.0;
        bool removeCarrier, autoTune;
        Canceller(const IfSettings& s, double rate, double center, double width, CochannelMode m, std::size_t taps);
        void process(cf32* data, std::size_t count);
    };
    IfSettings settings_;
    double rate_ = 0.0, tunedHz_ = 0.0, sidebandShift_ = 0.0;
    CochannelMode mode_ = CochannelMode::None;
    IqNoiseBlanker blanker_;
    Nco passDown_, passUp_;
    std::unique_ptr<ComplexDecimator> passFilter_;
    std::vector<cf32> passOutput_;
    bool emptyPassband_ = false;
    std::vector<Rejector> notches_;
    std::unique_ptr<SpectralGate> gate_;
    std::unique_ptr<Canceller> canceller_;
};
} // namespace sdrx
