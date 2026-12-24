#pragma once

#include "analysis/AudioStream.h"
#include "dsp/Fft.h"
#include <limits>
#include <vector>

namespace sdrx::audio {

inline constexpr double missing = std::numeric_limits<double>::quiet_NaN();

enum class Component { Left, Right, Mid, Side };
float sample(Stereo frame, Component component) noexcept;

struct Level {
    double rmsDb = missing, peakDb = missing, peakToPeak = missing;
};
struct Levels {
    Level left, right, selected;
    double correlation = missing; // AC-coupled Pearson correlation
    double balanceDb = missing;   // right minus left
    bool clipped = false;
};
Levels measureLevels(std::span<const Stereo> audio, Component component);

enum class Edge { Free, Rising, Falling };
struct Scope {
    std::size_t first = 0, count = 0, preTrigger = 0;
    bool triggered = false;
};
Scope scopeWindow(std::span<const Stereo> history, std::size_t frames,
                  Edge edge, Component source, float threshold);

struct Loudness {
    double momentary = missing, shortTerm = missing, integrated = missing;
    double rangeLu = missing, truePeakDb = missing;
};

// BS.1770 K weighting and stereo weights at the input rate. One block every
// 100 ms. Histogram bins bound the cost of the two-pass gate for long runs.
class LoudnessMeter {
public:
    explicit LoudnessMeter(unsigned sampleRate=48000);
    void add(Stereo frame);
    Loudness read() const { return levels_; }
private:
    struct Filter {
        double z1 = 0, z2 = 0;
        double run(double x, const std::array<double,5>& coefficients);
    };
    struct Bucket { double sum = 0; std::uint64_t count = 0; };
    Filter shelf_[2], highpass_[2];
    std::array<double,5> shelfCoefficients_, highpassCoefficients_;
    unsigned rate_, factor_, peakPos_=0;
    std::array<std::array<float,24>,3> phases_{};
    std::array<Stereo,48> peakHistory_{};
    double maximum_=0;
    void truePeak(Stereo);
    std::array<double,30> history_{};
    std::array<Bucket,1001> histogram_{};
    std::array<Bucket,1001> shortHistogram_{};
    std::uint64_t blocks_ = 0;
    unsigned samples_ = 0;
    double power_ = 0;
    Loudness levels_;
};

enum class ToneState { Off, Resolution, Clipped, NoTone, Unstable, Impure, Locked };
struct Tone {
    ToneState state = ToneState::Off;
    double frequencyHz = missing, snrDb = missing, sinadDb = missing;
    double thdPercent = missing, thdnPercent = missing;
    unsigned lastHarmonic = 0;
    std::array<double,9> harmonicsDbc{}; // second through tenth, up to lastHarmonic
};

// Explicit, stationary single-tone test only. Independent of display window.
class ToneMeter {
public:
    explicit ToneMeter(std::size_t n,double sampleRate=48000.);
    Tone measure(std::span<const float> signal, double expectedHz, bool overloaded, RealFft& fft);
    void reset();
private:
    std::vector<float> window_, residual_;
    std::vector<cf32> bins_;
    std::vector<double> fitted_;
    double sum_ = 0, energy_ = 0;
    double previousHz_ = 0, previousDb_ = 0;
    unsigned stable_ = 0;
    double rate_;
};

} // namespace sdrx::audio
