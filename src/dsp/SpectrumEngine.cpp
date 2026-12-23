#include "dsp/SpectrumEngine.h"
#include "dsp/StreamKernels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <stdexcept>

namespace {
std::size_t checkedSpectrumSize(std::size_t size) {
    if (size < 64 || size > sdrx::kMaxFftSize || (size & (size - 1)) != 0)
        throw std::invalid_argument("SpectrumEngine FFT size must be a power of two from 64 to 4194304");
    return size;
}
}

namespace sdrx {

namespace {
std::atomic_size_t pooledBytes{0};
bool reserveIdle(std::size_t bytes) {
    auto used=pooledBytes.load(std::memory_order_relaxed);
    do {
        if (bytes>SpectrumFramePool::maxIdleBytes-used) return false;
    } while (!pooledBytes.compare_exchange_weak(used,used+bytes,std::memory_order_relaxed));
    return true;
}
}
std::size_t SpectrumFramePool::idleBytes() { return pooledBytes.load(std::memory_order_relaxed); }

struct SpectrumFrameCache {
    std::mutex mutex;
    std::array<std::unique_ptr<SpectrumFrame>, 2> idle;
    ~SpectrumFrameCache() {
        for (const auto& slot:idle) if (slot)
            pooledBytes.fetch_sub(slot->storageBytes(),std::memory_order_relaxed);
    }
};
SpectrumFramePool::SpectrumFramePool() : cache_(std::make_shared<SpectrumFrameCache>()) {}
SpectrumFrameLease SpectrumFramePool::acquire() {
    std::unique_ptr<SpectrumFrame> frame;
    {
        std::lock_guard lock(cache_->mutex);
        for (auto& slot : cache_->idle) if (slot) {
            pooledBytes.fetch_sub(slot->storageBytes(),std::memory_order_relaxed);
            frame=std::move(slot);
            break;
        }
    }
    if (!frame) frame = std::make_unique<SpectrumFrame>();
    frame->inputNs=0; frame->timing.reset();
    frame->maxDb.clear();
    frame->rawDb.clear();
    return SpectrumFrameLease(frame.release(), {cache_});
}
void RecycleSpectrumFrame::operator()(SpectrumFrame* raw) const noexcept {
    std::unique_ptr<SpectrumFrame> frame(raw);
    if (auto pool = cache.lock()) {
        std::lock_guard lock(pool->mutex);
        for (auto& slot : pool->idle) if (!slot) {
            if (reserveIdle(frame->storageBytes())) {
                frame->timing.reset();
                slot=std::move(frame);
            }
            break;
        }
    }
}

SpectrumEngine::SpectrumEngine(double sampleRate, SpectrumConfig config)
    : sampleRate_(sampleRate), config_(config) {
    const auto size = checkedSpectrumSize(config.fftSize);
    if (!std::isfinite(sampleRate_) || sampleRate_ <= 0.0) {
        throw std::invalid_argument("SpectrumEngine sample rate must be positive");
    }
    if (config_.gpuFft && size >= (1u << 18)) gpu_ = GpuFft::create(size);
    if (!gpu_) fft_ = std::make_unique<Fft>(size);
    reset();
}

void SpectrumEngine::reset() {
    refreshWindow();
    history_.resize(config_.fftSize);
    if (gpu_) fftInput_.resize(config_.fftSize);
    averaged_.resize(config_.fftSize);
    restart();
}

void SpectrumEngine::restart() {
    sequence_ = 0;
    sampleEnd_ = 0;
    discardPartial();
    setMaxFrameRate(config_.maxFrameRate);
}

void SpectrumEngine::discardPartial(std::uint64_t skippedSamples) {
    sampleEnd_ += skippedSamples;
    writeIndex_ = 0;
    hasAverage_ = false;
    resetPeaks_ = true;
    lastWindowEnd_ = 0;
    nextFrameSample_ = static_cast<double>(sampleEnd_) + config_.fftSize;
}

void SpectrumEngine::updateDisplay(const SpectrumConfig& config) {
    if (!config_.sameTransform(config))
        throw std::invalid_argument("A different FFT size or backend needs a new SpectrumEngine");
    const bool windowChanged = config.window != config_.window;
    const bool cadenceChanged = config.maxFrameRate != config_.maxFrameRate
                             || config.overlapPercent != config_.overlapPercent;
    config_ = config;
    if (windowChanged) {
        // The ring contains raw IQ. Only the coefficients and window-dependent
        // statistics need replacing, even midway through a 4M-sample window.
        refreshWindow();
        hasAverage_ = false;
        resetPeaks_ = true;
    }
    if (cadenceChanged) setCadence(config.maxFrameRate, config.overlapPercent);
}

void SpectrumEngine::setCadence(double rate, double overlapPercent) {
    config_.maxFrameRate = rate;
    config_.overlapPercent = std::clamp(std::isfinite(overlapPercent) ? overlapPercent : 0.0, 0.0, kMaxFftOverlapPercent);
    const double naturalHop = std::round(config_.fftSize * (1.0 - config_.overlapPercent / 100.0));
    const double manualHop = rate > 0.0 ? std::ceil(sampleRate_ / rate) : 0.0;
    hopSamples_ = std::max(static_cast<double>(naturalHop), manualHop);
    if (lastWindowEnd_ != 0) nextFrameSample_ = static_cast<double>(lastWindowEnd_) + hopSamples_;
}

void SpectrumEngine::refreshWindow() {
    window_ = makeWindow(config_.fftSize, config_.window);
    double sum = 0.0, energy=0;
    for (double value : window_) {
        sum += value;
        energy += value*value;
    }
    enbwHz_=sampleRate_*energy/(sum*sum);
    coherentGain_ = sum / static_cast<double>(config_.fftSize);
    const double n = static_cast<double>(config_.fftSize);
    // Complex IQ uses a two-sided FFT: a unit complex carrier is 0 dBFS.
    powerScale_ = 1.0 / (n * n * coherentGain_ * coherentGain_);
}

void SpectrumEngine::appendHistory(const cf32* samples, std::size_t count) {
    if (count >= history_.size()) {
        std::copy_n(samples + (count - history_.size()), history_.size(), history_.begin());
        writeIndex_ = 0;
        return;
    }
    const auto first = std::min(count, history_.size() - writeIndex_);
    std::copy_n(samples, first, history_.data() + writeIndex_);
    std::copy_n(samples + first, count - first, history_.data());
    writeIndex_ = (writeIndex_ + count) & (history_.size() - 1);
}

void SpectrumEngine::process(const cf32* samples, std::size_t count, const FrameSink& sink) {
    if (!sink) { processOwned(samples, count, {}); return; }
    processOwned(samples, count, [&](SpectrumFrameLease frame) { sink(std::move(*frame)); });
}

std::size_t SpectrumEngine::processOwned(const cf32* samples, std::size_t count, const OwnedSink& sink) {
    std::size_t skipped = 0;
    std::size_t offset = 0;
    while (offset < count) {
        const double needed = std::max(1.0, nextFrameSample_ - static_cast<double>(sampleEnd_));
        const bool windowReady = needed <= static_cast<double>(count - offset);
        const auto take = windowReady ? static_cast<std::size_t>(needed) : count - offset;
        appendHistory(samples + offset, take);
        offset += take;
        sampleEnd_ += take;
        if (windowReady) {
            lastWindowEnd_ = sampleEnd_;
            nextFrameSample_ = static_cast<double>(sampleEnd_) + hopSamples_;
            if (sink) {
                auto frame = framePool_.acquire();
                buildFrame(*frame);
                sink(std::move(frame));
            } else ++skipped;
        }
    }
    return skipped;
}

void SpectrumEngine::buildFrame(SpectrumFrame& frame) {
    // Preserve raw IQ for the next overlapping window. The FFT and window
    // function both mutate their input, so operate on a chronological copy.
    const auto first = history_.size() - writeIndex_;
    // Window while linearizing the ring, saving a full read/write pass at large N.
    auto* input=fft_ ? fft_->input():fftInput_.data();
    const auto copyWindow = [&](const cf32* src, std::size_t dst, std::size_t count) {
        detail::streamKernels().windowIq(src, window_.data()+dst, input+dst, count);
    };
    copyWindow(history_.data() + writeIndex_, 0, first);
    copyWindow(history_.data(), first, writeIndex_);
    if (gpu_ && !gpu_->forward(fftInput_.data(), fftInput_.data())) {
        gpu_.reset();
        fft_ = std::make_unique<Fft>(config_.fftSize);
        input=fft_->input();
        std::vector<cf32>().swap(fftInput_);
        copyWindow(history_.data() + writeIndex_, 0, first);
        copyWindow(history_.data(), first, writeIndex_);
    }
    const auto* spectrum=fft_ ? fft_->executePrepared():input;

    frame.db.resize(config_.fftSize);
    frame.centerFrequency = 0;
    frame.sampleRate = sampleRate_;
    frame.enbwHz=enbwHz_;
    frame.window=config_.window;
    frame.fftSize = config_.fftSize;
    frame.sequence = ++sequence_;
    frame.resetPeaks = resetPeaks_;
    resetPeaks_ = false;

    const std::size_t half = config_.fftSize / 2;
    frame.sampleEnd = sampleEnd_;
    frame.sampleStart=sampleEnd_-config_.fftSize;
    frame.mergedFrames=frame.rfRevision=frame.timeEpoch=0;
    frame.gapBefore=frame.timingUnknown=false;
    frame.mergedPeak={};
    const float attack = std::clamp(config_.smoothing, 0.0f, 0.99f);
    const float decay = config_.decay < 0.0f ? attack : std::clamp(config_.decay, 0.0f, 0.99f);
    const bool keepRaw = config_.separateWaterfall && hasAverage_ && (attack > 0 || decay > 0);
    if (keepRaw) frame.rawDb.resize(config_.fftSize);
    detail::SpectrumPeak peak;
    for (std::size_t dst : {std::size_t{0}, half}) {
        const auto part = detail::streamKernels().spectrumDb(spectrum + (dst ^ half), averaged_.data()+dst,
            frame.db.data()+dst, keepRaw ? frame.rawDb.data()+dst : nullptr, half, powerScale_, attack, decay, hasAverage_);
        peak.include(part.db, dst + part.bin);
    }
    hasAverage_ = true;

    frame.peakDb = peak.db;
    frame.peakBin = peak.bin;
}

} // namespace sdrx
