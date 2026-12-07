#pragma once

#include "core/Types.h"
#include "dsp/DspUtil.h"
#include "dsp/Fft.h"
#include "dsp/GpuFft.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace sdrx {

struct SpectrumConfig {
    std::size_t fftSize = 4096;
    WindowType window = WindowType::BlackmanHarris;
    float smoothing = 0.55f;
    float decay = -1.0f; // Negative follows smoothing for legacy callers.
    double maxFrameRate = 0.0; // Zero uses the natural cadence of the sliding FFT.
    bool separateWaterfall = false;
    double overlapPercent = 0.0;
    bool gpuFft = true;
    bool operator==(const SpectrumConfig&) const = default;
};

struct SpectrumFrame {
    std::vector<float> db; // Complete complex spectrum, negative frequencies first.
    double sampleRate = 0.0;
    std::size_t fftSize = 0;
    std::uint64_t sequence = 0;
    float peakDb = -200.0f;
    std::size_t peakBin = 0;
    // Optional per-bin maximum over frames coalesced for one UI update.
    // db remains the latest live trace; an empty maxDb means no coalescing.
    std::vector<float> maxDb;
    std::vector<float> rawDb; // Unsmoothed power for independent waterfall smoothing.
    std::uint64_t sampleEnd = 0; // Input samples elapsed, including known gaps and skipped windows.
    double centerFrequency = 0.0;
    const std::vector<float>& instantaneousDb() const { return rawDb.empty() ? db : rawDb; }
    const std::vector<float>& peakInput() const { return maxDb.empty() ? instantaneousDb() : maxDb; }
};

struct SpectrumFrameCache;
struct RecycleSpectrumFrame {
    std::weak_ptr<SpectrumFrameCache> cache;
    void operator()(SpectrumFrame*) const noexcept;
};
using SpectrumFrameLease = std::unique_ptr<SpectrumFrame, RecycleSpectrumFrame>;
class SpectrumFramePool {
public:
    SpectrumFramePool();
    SpectrumFrameLease acquire();
private:
    std::shared_ptr<SpectrumFrameCache> cache_;
};

class SpectrumEngine {
public:
    using FrameSink = std::function<void(SpectrumFrame&&)>;
    using OwnedSink = std::function<void(SpectrumFrameLease)>;

    explicit SpectrumEngine(double sampleRate, SpectrumConfig config = {});

    // An empty sink advances the IQ history while skipping FFT work.
    void process(const cf32* samples, std::size_t count, const FrameSink& sink);
    void processOwned(const cf32* samples, std::size_t count, const OwnedSink& sink);
    void setCadence(double maxFrameRate, double overlapPercent);
    void setMaxFrameRate(double rate) { setCadence(rate, config_.overlapPercent); }
    void reset();
    void discardPartial(std::uint64_t skippedSamples = 0);
    void restart();

    const SpectrumConfig& config() const { return config_; }
    double sampleRate() const { return sampleRate_; }
    bool usingGpu() const { return bool(gpu_); }
    double binWidth() const { return sampleRate_ / static_cast<double>(config_.fftSize); }
    double hopSamples() const { return hopSamples_; }

private:
    void buildFrame(SpectrumFrame& frame);
    SpectrumFramePool framePool_;
    void appendHistory(const cf32* samples, std::size_t count);
    void refreshWindow();

    double sampleRate_;
    SpectrumConfig config_;
    std::unique_ptr<Fft> fft_;
    std::unique_ptr<GpuFft> gpu_;
    std::vector<float> window_;
    double coherentGain_ = 1.0;
    double powerScale_ = 1.0;
    std::vector<cf32> history_;
    std::vector<cf32> fftInput_;
    std::vector<float> averaged_;
    std::size_t writeIndex_ = 0;
    bool hasAverage_ = false;
    std::uint64_t sequence_ = 0;
    std::uint64_t sampleEnd_ = 0;
    std::uint64_t lastWindowEnd_ = 0;
    double hopSamples_ = 0.0;
    double nextFrameSample_ = 0.0;
};

} // namespace sdrx
