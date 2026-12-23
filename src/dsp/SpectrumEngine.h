#pragma once

#include "core/Types.h"
#include "core/ReceiverTiming.h"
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
    bool sameTransform(const SpectrumConfig& other) const {
        return fftSize == other.fftSize && gpuFft == other.gpuFft;
    }
};

// A waterfall row may contain peaks from several FFT windows. Keep the
// strongest window's own clock separate from the newest live trace.
struct PeakWindow {
    std::uint64_t start=0, end=0;
    float power=-200.f;
    bool valid() const { return end>start; }
};

struct SpectrumFrame {
    std::vector<float> db; // Complete complex spectrum, negative frequencies first.
    double sampleRate = 0.0;
    std::size_t fftSize = 0;
    std::uint64_t sequence = 0;
    double enbwHz = 0; // Noise bandwidth of a single complex bin.
    WindowType window = WindowType::Rectangular;
    float peakDb = -200.0f;
    std::size_t peakBin = 0;
    // Optional per-bin maximum over frames coalesced for one UI update.
    // db remains the latest live trace; an empty maxDb means no coalescing.
    std::vector<float> maxDb;
    std::vector<float> rawDb; // Unsmoothed power for independent waterfall smoothing.
    std::uint64_t sampleEnd = 0; // Input samples elapsed, including known gaps and skipped windows.
    double centerFrequency = 0.0;
    std::uint64_t sampleStart=0, rfRevision=0, timeEpoch=0;
    std::uint64_t mergedFrames=0;
    bool gapBefore=false, timingUnknown=false;
    PeakWindow mergedPeak{};
    std::size_t storageBytes() const {
        return sizeof(*this)+(db.capacity()+rawDb.capacity()+maxDb.capacity())*sizeof(float);
    }
    PeakWindow peakWindow() const {
        return mergedPeak.valid() ? mergedPeak : PeakWindow{sampleStart,sampleEnd,peakDb};
    }
    void retainOlderTiming(const SpectrumFrame& older) {
        const auto here=peakWindow(), previous=older.peakWindow();
        mergedPeak=previous.power>here.power ? previous : here;
        mergedFrames+=older.mergedFrames+1;
        gapBefore|=older.gapBefore;
        timingUnknown|=older.timingUnknown;
    }
    std::int64_t inputNs=0; // Last source block of the displayed FFT window.
    std::shared_ptr<SpectrumTiming> timing;
    bool resetPeaks = false; // Do not merge peaks from before an IQ gap or window change.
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
    static constexpr std::size_t maxIdleBytes=128u<<20;
    static std::size_t idleBytes();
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
    // Return the number of due windows consumed without a sink.
    std::size_t processOwned(const cf32* samples, std::size_t count, const OwnedSink& sink);
    void setCadence(double maxFrameRate, double overlapPercent);
    void updateDisplay(const SpectrumConfig& config);
    void setMaxFrameRate(double rate) { setCadence(rate, config_.overlapPercent); }
    void reset();
    void discardPartial(std::uint64_t skippedSamples = 0);
    void restart();

    const SpectrumConfig& config() const { return config_; }
    double sampleRate() const { return sampleRate_; }
    bool usingGpu() const { return bool(gpu_); }
    unsigned fftWorkers() const { return fft_ ? fft_->lastWorkers():0; }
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
    double coherentGain_ = 1.0, enbwHz_ = 0;
    double powerScale_ = 1.0;
    std::vector<cf32> history_;
    std::vector<cf32> fftInput_;
    std::vector<float> averaged_;
    std::size_t writeIndex_ = 0;
    bool hasAverage_ = false;
    bool resetPeaks_ = true;
    std::uint64_t sequence_ = 0;
    std::uint64_t sampleEnd_ = 0;
    std::uint64_t lastWindowEnd_ = 0;
    double hopSamples_ = 0.0;
    double nextFrameSample_ = 0.0;
};

} // namespace sdrx
