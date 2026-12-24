#pragma once
#include "dsp/PowerWindow.h"
#include "dsp/AudioTaps.h"
#include "dsp/FmMultipathEqualizer.h"
#include "dsp/Subtone.h"
#include <limits>

#include "core/Types.h"
#include "dsp/Fir.h"
#include "dsp/StreamKernels.h"
#include "dsp/IfProcessor.h"
#include "dsp/ChannelProbe.h"
#include "dsp/LiquidDsp.h"
#include "dsp/Resampler.h"
#include "dsp/WfmStereoDecoder.h"
#include "dsp/SignalConditioner.h"
#include "dsp/SignalClassifier.h"
#include "dsp/RdsDecoder.h"
#include "dsp/AmSyncDemodulator.h"
#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>

namespace sdrx {

enum class DemodMode { Nfm, Am, Wfm, Usb, Lsb, Cw, Dsb, Raw, Plugin };
const char* demodModeName(DemodMode mode);
DemodMode demodModeFromString(std::string_view name);

class PluginManager;
struct DemodParams {
    std::string pluginMode;
    Subtone subtone;
    DemodMode mode = DemodMode::Nfm;
    double offsetHz = 25000.0;
    double bandwidthHz = 12500.0;
    double volume = 0.7; // Master volume is applied after plugins by ReceiverEngine.
    double squelchDb = -95.0;
    bool squelchEnabled = true;
    double cwShiftHz = 700.0;
    bool multipath = false;
    bool antiFading = false;
    bool lockCarrier = false;
    bool stickyLock = false;
    bool deemphasis = true;
    bool wfmStereo = true;
    double deemphasisUs = 75.0;
    bool rdsEnabled = false;
    bool noiseBlanker = false;
    double noiseBlankerThreshold = 8.0;
    bool noiseReduction = false;
    double noiseReductionStrength = 0.5;
    bool notchEnabled = false;
    double notchHz = 1000.0;
    double notchWidthHz = 100.0;
    double noiseBlankerPulseUs = 12.0;
    double noiseBlankerWindowMs = 2.0;
    bool audioBlanker = false;
    double audioBlankerThresholdDb = 16.0;
    double audioBlankerPulseUs = 50.0;
    double audioBlankerWindowMs = 30.0;
    bool audioFilter = false;
    double audioHighpassHz = 0.0, audioLowpassHz = 0.0; // Zero uses the mode's default audio passband.
    bool agc = false;
    double agcThresholdDb = -50.0;
    double agcDecayMs = 500.0;
    bool agcHang = false;
    IfSettings ifSettings;
    bool snrSquelch = false;
    double snrThresholdDb = 10.0;
    double tunedHz = 0.0; // Absolute RF reference for fixed notches and measurement metadata.
    bool operator==(const DemodParams&) const = default;
};

class Demodulator {
public:
    explicit Demodulator(double sourceSampleRate, DemodParams params = {});
    ~Demodulator();
    void setParams(const DemodParams& params);
    DemodParams params() const;
    void process(const cf32* input, std::size_t count, std::vector<float>& audio);
    // Always returns interleaved left/right at 48 kHz. Use either process or
    // processStereo for a given input stream, never both for the same samples.
    void processStereo(const cf32* input, std::size_t count, std::vector<float>& audio);
    void processStereo(const cf32* input, std::size_t count, std::vector<float>& audio,
                       const DemodParams& blockParams, AudioTaps* taps = nullptr);
    void reset();
    void setPluginHost(PluginManager* host,unsigned id) { pluginHost_=host; channelId_=id; }
    void setSourceRate(double rate); // DSP thread only, before the first block at a new rate.
    double sourceRate() const { return sourceRate_; }
    // DSP worker only, after processing a block. Pending UI changes belong to the next block.
    DemodMode processedMode() const { return current_.mode; }
    bool processedAgc() const { return current_.agc; }
    const std::vector<cf32>& processedIf() const { return channel_; } // DSP worker only
    const DemodParams& processedParams() const { return current_; }
    // DSP worker only, after a WFM block that produced channel samples.
    const std::vector<float>& wfmMultiplex() const { return demodulated_; }
    ChannelProbe& probe() { return probe_; }
    double channelRate() const { return channelRate_; }
    double audioLevelDb() const { return audioLevelDb_.load(std::memory_order_relaxed); }
    double audioRate() const { return kAudioSampleRate; }
    PowerWindow& powerWindow() {return powerWindow_;}
    float referencePowerDb() const { return referencePowerDb_.load(std::memory_order_relaxed); }
    float channelPowerDb() const { return channelPowerDb_.load(std::memory_order_relaxed); }
    bool squelchOpen() const { return squelchOpen_.load(std::memory_order_relaxed); }
    bool stereoLocked() const { return stereoLocked_.load(std::memory_order_relaxed); }
    double stereoBlend() const { return stereoBlend_.load(std::memory_order_relaxed); }
    double squelchSnrDb() const { return snrDb_.load(std::memory_order_relaxed); }
    RdsSnapshot rdsStatus() const;
    SignalEstimate classification() const;
    struct ScanReading {
        std::uint64_t sequence = 0;
        double tunedHz = 0;
        bool open = false;
        SignalEstimate estimate;
    };
    ScanReading scanReading() const;

private:
    void configure(const DemodParams& params);
    void processInternal(const cf32* input, std::size_t count, std::vector<float>& audio,
                         bool stereo, DemodParams requested, AudioTaps* taps = nullptr);
    PluginManager* pluginHost_=nullptr;
    unsigned channelId_=0;
    SubtoneGate subtoneGate_;
    bool rfOpen_=false;
    double sourceRate_;
    mutable std::mutex mutex_;
    DemodParams pending_;
    DemodParams current_;
    bool configured_ = false;
    double channelRate_ = kAudioSampleRate;
    Nco nco_;
    Nco audioBfo_;
    std::vector<std::unique_ptr<ComplexDecimator>> decimators_;
    std::unique_ptr<ComplexDecimator> channelFilter_;
    std::unique_ptr<RationalResampler> resampler_;
    std::unique_ptr<RationalResampler> tapResampler_;
    std::vector<float> tapAudio_;
    bool tapActive_ = false;
    std::unique_ptr<RationalResampler> rawQResampler_;
    std::unique_ptr<FmDiscriminator> fmDiscriminator_;
    std::unique_ptr<WfmStereoDecoder> stereoDecoder_;
    IqNoiseBlanker noiseBlanker_;
    IfProcessor ifProcessor_;
    ChannelProbe probe_;
    // Dedicated, continuous pre-filter measurement. The UI consumes its own probe frames.
    static constexpr std::size_t snrWindow = 512;
    ProbeTransform snrTransform_{snrWindow};
    ProbeReading snrInput_;
    std::atomic<double> snrDb_{std::numeric_limits<double>::quiet_NaN()};
    AudioConditioner audioConditioner_;
    std::atomic<double> audioLevelDb_{-180.0};
    std::unique_ptr<RdsDecoder> rdsDecoder_;
    SignalClassifier classifier_;
    FmMultipathEqualizer equalizer_;
    AmSyncDemodulator amSync_;
    mutable std::mutex metadataMutex_;
    RdsSnapshot rdsSnapshot_;
    ScanReading scanReading_;
    double resamplerCutoff_ = -1.0;
    float deemphasisAlpha_ = 0.0f;
    float dcPole_ = 0.999f;
    std::vector<cf32> mixed_;
    std::vector<cf32> stageA_;
    std::vector<cf32> stageB_;
    std::vector<cf32> channel_;
    std::vector<float> demodulated_;
    std::vector<float> stereoAudio_, monoAudio_;
    std::vector<float> rawQ_, rawQAudio_;
    detail::AudioState audioFilterState_;
    double squelchHoldSeconds_ = 0.0;
    double gate_ = 0.0;
    PowerWindow powerWindow_;
    std::atomic<float> referencePowerDb_{-200.0f};
    std::atomic<float> channelPowerDb_{-200.0f};
    std::atomic<bool> squelchOpen_{false};
    std::atomic<bool> stereoLocked_{false};
    std::atomic<double> stereoBlend_{0.0};
};

} // namespace sdrx
