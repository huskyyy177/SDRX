#pragma once
#include "dsp/ChannelPair.h"

#include "core/Types.h"
#include "dsp/Fft.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace sdrx {

// A short IQ impulse is replaced by the last clean sample. The detector uses
// a clipped power average so that impulses cannot raise their own threshold.
// Sustained changes are admitted after the short blanking limit.
class IqNoiseBlanker {
public:
    explicit IqNoiseBlanker(double sampleRate = 240000.0);
    void configure(double sampleRate, double threshold = 8.0, double pulseUs = 12.0, double windowMs = 2.0);
    void process(cf32* samples, std::size_t count);
    void processAudio(float* samples, std::size_t frames, unsigned channels);
    void reset();
    std::uint64_t blankedSamples() const { return blankedSamples_; }

private:
    double sampleRate_ = 240000.0;
    bool shouldBlank(double power);
    double threshold_ = 0.0;
    double pulseUs_ = 0.0;
    double windowMs_ = 0.0;
    double thresholdSquared_ = 64.0;
    double averageAlpha_ = 0.001;
    double averagePower_ = 0.0;
    cf32 lastClean_{};
    std::size_t maximumBlank_ = 2;
    std::size_t consecutiveBlank_ = 0;
    std::uint64_t blankedSamples_ = 0;
    bool initialized_ = false;
};

struct SignalConditionerParams {
    bool noiseReduction = false;
    double noiseReductionStrength = 0.5;
    bool notchEnabled = false;
    double notchHz = 1000.0;
    double notchWidthHz = 100.0;
    bool impulseBlanker = false;
    double impulseThresholdDb = 16.0;
    double impulsePulseUs = 50.0;
    double impulseWindowMs = 30.0;
    bool audioFilter = false;
    double highpassHz = 180.0, lowpassHz = 3300.0;
    bool agc = false;
    double agcThresholdDb = -50.0;
    double agcDecayMs = 500.0;
    bool agcHang = false;
};

// Decision-directed Wiener suppression with a speech-presence weighted noise
// tracker. A local spectral median seeds the tracker without a silent pre-roll.
// Stereo channels share a gain spectrum to preserve the stereo image.
// process() always emits exactly the supplied frame count and accepts arbitrary
// block sizes. Enabled spectral reduction adds 512 frames of latency, including
// at zero strength; bypass has zero latency. All processing storage is bounded.
class AudioConditioner {
public:
    explicit AudioConditioner(double sampleRate = kAudioSampleRate);
    void configure(const SignalConditionerParams& params);
    void process(float* samples, std::size_t frames, unsigned channels = 1, float* beforeAgc = nullptr);
    bool transitioning() const { return prime_ != 0 || wet_ != (params_.noiseReduction ? 1.f : 0.f); }
    void reset();
    double levelDb() const;
    static constexpr std::size_t noiseReductionLatencyFrames() { return kFftSize; }

private:
    static constexpr std::size_t kFftSize = 512;
    static constexpr std::size_t kHopSize = kFftSize / 2;
    static constexpr std::size_t kBins = kFftSize / 2 + 1;


    void updateNotch();
    void processSpectrum();
    void resetSpectrum();
    bool started_=false;
    std::size_t prime_=0;
    float wet_=0;


    double sampleRate_;
    SignalConditionerParams params_;
    unsigned channels_ = 1;
    RealFft fft_{kFftSize};
    std::array<float, kFftSize> time_{};
    std::array<float, kFftSize> window_{};
    std::array<std::array<float, kFftSize>, 2> input_{};
    std::array<std::array<float, kFftSize>, 2> overlap_{};
    std::array<std::array<cf32, kBins>, 2> bins_{};
    std::array<float, kBins> powers_{}, estimates_{};
    std::array<float, kBins> noise_{};
    std::array<float, kBins> priorCleanPower_{};
    std::array<float, kBins> gains_{};
    detail::ChannelPair notchZ1_, notchZ2_;
    IqNoiseBlanker audioBlanker_{kAudioSampleRate};
    detail::ChannelPair filterDc_, filterLow_;
    float highAlpha_ = 0.0f, lowAlpha_ = 0.0f;
    float envelope_ = 0.0f, gain_ = 1.0f;
    float attack_ = 0.0f, release_ = 0.0f;
    float agcFloor_ = 0.0f;
    std::size_t hangRemaining_ = 0;
    std::size_t cursor_ = 0;
    std::size_t hopCount_ = 0;
    bool noiseInitialized_ = false;
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0;
};

} // namespace sdrx
