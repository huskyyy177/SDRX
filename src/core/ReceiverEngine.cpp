#include "core/ReceiverEngine.h"
#include "core/BurstCapture.h"
#include "core/IqTrigger.h"
#include "dsp/AnalysisBank.h"
#include "audio/VstEffect.h"
#include "core/TuningLimits.h"
#include "dsp/LoadGuard.h"
#include "audio/AudioStreamBus.h"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <avrt.h>
#endif

namespace sdrx {
namespace {
constexpr auto kSourceBlock = IqBlockPool::maxRead;

#ifdef _WIN32
class AudioWorkerPriority {
    HANDLE task_ = nullptr;
public:
    explicit AudioWorkerPriority(bool playback) {
        DWORD index = 0;
        if (playback) task_ = AvSetMmThreadCharacteristicsW(L"Audio", &index);
        if (task_) AvSetMmThreadPriority(task_, AVRT_PRIORITY_LOW);
    }
    ~AudioWorkerPriority() { if (task_) AvRevertMmThreadCharacteristics(task_); }
};
#endif

// Wall time spent processing blocks, as a percentage of one worker's time.
class WorkerLoadWindow {
    using Clock = std::chrono::steady_clock;
    Clock::time_point start_ = Clock::now();
    Clock::duration busy_{};
public:
    // Return the completed measurement interval for rates sampled alongside the load.
    double record(Clock::time_point began, std::atomic<double>& percent) {
        const auto end = Clock::now();
        busy_ += end - began;
        const double elapsed = std::chrono::duration<double>(end - start_).count();
        if (elapsed < 0.5) return 0.0;
        percent.store(std::min(100.0, std::chrono::duration<double>(busy_).count() * 100.0 / elapsed),
                      std::memory_order_relaxed);
        start_ = end;
        busy_ = {};
        return elapsed;
    }
};
// A plain mutex is not fair: a paced reader can repeatedly win it and freeze
// the UI for seconds. Announce controls before locking so the next reader must
// yield until every queued control has completed.
void observeWait(std::atomic<std::int64_t>& peak,std::chrono::steady_clock::time_point start) {
    const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
    auto old=peak.load(std::memory_order_relaxed);
    while (old<elapsed && !peak.compare_exchange_weak(old,elapsed,std::memory_order_relaxed)) {}
}
class SourceControlLock {
public:
    SourceControlLock(std::mutex& mutex, std::condition_variable& ready, std::atomic<unsigned>& pending,std::atomic<std::int64_t>& peak)
        : lock_(mutex, std::defer_lock), ready_(ready), pending_(pending) {
        const auto start=std::chrono::steady_clock::now();
        pending_.fetch_add(1, std::memory_order_acq_rel);
        try { lock_.lock();observeWait(peak,start); }
        catch (...) {
            pending_.fetch_sub(1, std::memory_order_acq_rel);
            ready_.notify_all();
            throw;
        }
    }
    ~SourceControlLock() {release();}
    void release() {
        if (!lock_.owns_lock()) return;
        pending_.fetch_sub(1, std::memory_order_acq_rel);
        lock_.unlock();
        ready_.notify_all();
    }
private:
    std::unique_lock<std::mutex> lock_;
    std::condition_variable& ready_;
    std::atomic<unsigned>& pending_;
};
double checkedRate(const ISampleSource* source) {
    if (source == nullptr) throw std::invalid_argument("Receiver requires a sample source");
    return source->info().sampleRate;
}
DemodParams secondaryDefaults(double rate, DemodParams params) {
    params.offsetHz = 0.0;
    const bool sideband = params.mode == DemodMode::Usb || params.mode == DemodMode::Lsb;
    params.bandwidthHz = std::min(params.bandwidthHz, maximumBandwidth(rate) * (sideband ? 0.5 : 1.0));
    params.volume = 0.7;
    return params;
}
} // namespace

ReceiverEngine::ReceiverEngine(std::unique_ptr<ISampleSource> source, SpectrumConfig spectrumConfig,
                               DemodParams demodParams, PluginManager* plugins, std::uint64_t receiverId)
    : receiverId_(receiverId), source_(std::move(source)),
      plugins_(plugins), masterVolume_(demodParams.volume), spectrumConfig_(spectrumConfig) {
    const double rate = checkedRate(source_.get());
    channels_[0] = std::make_shared<Channel>(rate, demodParams);
    channels_[0]->enabled = true;
    channels_[0]->weight = 1.0;
    channels_[1] = std::make_shared<Channel>(rate, secondaryDefaults(rate, demodParams));
    sourcePpm_ = source_->frequencyCorrectionPpm();
}
ReceiverEngine::~ReceiverEngine() { stop(); }
void ReceiverEngine::setAudioLatency(int ms) {
    audioLatencyMs_ = std::clamp(ms, 20, 250);
    audioOutput_.setLatency(audioLatencyMs_);
    for (auto& endpoint : vfoOutputs_) if (endpoint) endpoint->setLatency(audioLatencyMs_);
}
void ReceiverEngine::setAudioEffect(std::shared_ptr<VstEffect> effect, int vfo) {
    if (vfo < -1 || vfo >= kMaxVfos) return;
    std::lock_guard lock(effectMutex_);
    if (vfo == -1) effect_ = std::move(effect);
    else {
        channelEffects_[vfo] = std::move(effect);
        if (channelEffects_[vfo]) effectMask_.fetch_or(1u << vfo);
        else effectMask_.fetch_and(~(1u << vfo));
    }
}

void ReceiverEngine::setError(std::string message) {
    { std::lock_guard lock(errorMutex_); error_ = message; }
    if (!message.empty()) spdlog::error("Receiver: {}", message);
}
std::string ReceiverEngine::lastError() const {
    std::lock_guard lock(errorMutex_); return error_;
}
bool ReceiverEngine::start(bool enableAudio) {
    if (running()) return audioOutput_.running();
    // Join workers left behind by EOF or a device error before resetting DSP state.
    stopStreams(false);
    { std::lock_guard lock(errorMutex_); error_.clear(); }
    try {
        std::string error;
        if (!source_->start(&error)) {
            setError(error.empty() ? source_->lastError() : error);
            if (lastError().empty()) setError("无法启动信号源");
            return false;
        }
        timing_=std::make_shared<SpectrumTiming>();
        startedNs_=monotonicNs();stoppedNs_=0;lastBlockNs_=lastBlockUtcMs_=0;lastLoss_=0;fftWorkers_=0;
        blocks_.reset(); pendingRfGap_={}; ++rfRevision_; rfBarrier_=++dspVersion_;
        bankChannels_=0; bankBins_=0; bankOversampling_=0;
        staleIq_=0; dspResets_=0; iqGaps_=0; appliedRf_=0;controlPeakNs_=readWaitPeakNs_=0;
        iqCorrection_.reset(); history_.reset(); historySeconds_=0;
        iqPrefix_.clear(); audioPrefix_.clear(); iqPrefixSeconds_=audioPrefixSeconds_=0; displayGuard_=0;
        queuedDspFrames_=audioPrefixAfter_=0;
        for (const auto& c : snapshotChannels()) if (c) { c->applied = 0; c->published=0; c->pending.clear(); if (auto m=c->native.load()) m->discontinuity(); }
        spectrumInput_.reset();
        spectrumRate_ = 0.0;
        ++spectrumEpoch_; spectrumHasBase_=false;
        spectrumGapSamples_ = 0;
        spectrumInputFinished_ = false;
        spectrumWorkerFinished_ = false;
        samplesRead_.store(0); samplesDropped_.store(0); spectrumFrames_.store(0);
        gpuFft_ = false;calibrationHold_=false;adcOverload_=false;
        mixDroppedFrames_ = 0; spectrumQueueDropped_ = 0; skippedFftWindows_ = 0;
        audioDropped_.store(0); dspLoad_.store(0); fftLoad_.store(0); fftFps_.store(0);
        if (plugins_ != nullptr) plugins_->reset();
        audioEnabled_ = enableAudio;
        bool audioOk = !enableAudio || audioOutput_.start(kAudioSampleRate, 2, audioLatencyMs_);
        if (!audioOk) spdlog::error("Audio output unavailable: {}", audioOutput_.lastError());
        routedAudioError_.clear();
        for (int id=0;id<kMaxVfos;++id) {
            auto& endpoint=vfoOutputs_[id]; endpoint.reset(); vfoOutputEnabled_[id]=false;
            if (!enableAudio || vfoOutputIds_[id].empty()) continue;
            endpoint=std::make_unique<AudioOutput>(); endpoint->selectDevice(vfoOutputIds_[id]);
            if (endpoint->start(kAudioSampleRate,2,audioLatencyMs_)) vfoOutputEnabled_[id]=true;
            else { audioOk=false; routedAudioError_+=" VFO "+vfoName(id)+": "+endpoint->lastError(); }
        }
        if (feeds_) { if (feeds_->sharedIq) feeds_->sharedIq->restart(); feeds_->iq.restart(); feeds_->audio.restart(); }
        sourceFinished_.store(false, std::memory_order_release);
        running_.store(true, std::memory_order_release);
        sourceThread_ = std::jthread([this](std::stop_token stop) { sourceLoop(stop); });
        spectrumThread_ = std::jthread([this](std::stop_token stop) { spectrumLoop(stop); });
        dspThread_ = std::jthread([this](std::stop_token stop) { dspLoop(stop); });
        spdlog::info("Receiver started: {} @ {:.0f} Sa/s", source_->info().name, source_->info().sampleRate);
        return audioOk;
    } catch (const std::exception& exception) {
        setError(std::string("启动失败: ") + exception.what()); stopStreams(false); return false;
    }
}
void ReceiverEngine::stopStreams(bool closeRecordings) {
    running_.store(false, std::memory_order_release);
    source_->requestStop();
    if (sourceThread_.joinable()) sourceThread_.request_stop();
    if (dspThread_.joinable()) dspThread_.request_stop();
    if (spectrumThread_.joinable()) spectrumThread_.request_stop();
    sourceControlReady_.notify_all();
    if (sourceThread_.joinable()) sourceThread_.join();
    if (dspThread_.joinable()) dspThread_.join();
    if (spectrumThread_.joinable()) spectrumThread_.join();
    source_->stop();
    sourceFinished_.store(true, std::memory_order_release);
    audioOutput_.stop();
    for (auto& endpoint:vfoOutputs_) if (endpoint) endpoint->stop();
    if (closeRecordings) { iqRecorder_.stop(); audioRecorder_.stop(); }
}
void ReceiverEngine::stop() {
    // Recording start may be waiting for a blocking device read. Cancel it before
    // acquiring the control lock, otherwise Stop could wait behind that read.
    running_.store(false, std::memory_order_release);
    source_->requestStop();
    sourceControlReady_.notify_all();
    std::lock_guard lock(recordingControlMutex_);
    stopStreams(true);
}
void ReceiverEngine::setFrameCallback(FrameCallback callback) {
    std::lock_guard lock(callbackMutex_); frameCallback_ = std::move(callback);
}
void ReceiverEngine::publishTuning(Channel& c,const DemodParams& before,const DemodParams& after) {
    // Caller holds control. A small in-band Doppler correction can use the
    // phase-continuous NCO. Dropping an in-flight read here would mark a DSP
    // gap and clear the decoder's accumulated image on every tracking tick.
    const auto version=++dspVersion_;
    const auto module=c.native.load();
    if (module && before.mode==after.mode && before.pluginMode==after.pluginMode &&
        before.bandwidthHz==after.bandwidthHz && c.dopplerSteps.size()<dspPages &&
        std::abs((before.tunedHz-before.offsetHz)-(after.tunedHz-after.offsetHz))<.01 &&
        module->tracksStep(before.tunedHz,after.tunedHz,after.bandwidthHz)) {
        c.dopplerSteps.push_back({version,before.offsetHz});
        return;
    }
    c.dopplerSteps.clear();
    ++c.revision;
    c.acceptFrom=version;
}
void ReceiverEngine::setDemodParams(const DemodParams& params) {
    auto& primary=*channels_[0];
    std::unique_lock control(primary.control);
    auto previous = primary.demod.params();
    previous.volume = params.volume; // Listener gain only affects tap D.
    if (previous != params) ++primary.audioRevision;
    masterVolume_.store(std::clamp(params.volume, 0.0, 1.5), std::memory_order_release);
    primary.demod.setParams(params);
    if (previous.offsetHz!=params.offsetHz || previous.mode!=params.mode || previous.tunedHz!=params.tunedHz ||
        previous.bandwidthHz!=params.bandwidthHz || previous.pluginMode!=params.pluginMode) {
        publishTuning(primary,previous,params);
    }
    control.unlock();
    const auto annotate = [&](const char* name, const std::string& value) {
        iqRecorder_.annotate(name, value); audioRecorder_.annotate(name, value);
    };
    if (previous.offsetHz != params.offsetHz) annotate("vfo_a.offset_hz", std::to_string(params.offsetHz));
    if (previous.mode != params.mode) annotate("vfo_a.mode", demodModeName(params.mode));
    if (previous.bandwidthHz != params.bandwidthHz) annotate("vfo_a.bandwidth_hz", std::to_string(params.bandwidthHz));
}
ReceiverEngine::Channels ReceiverEngine::snapshotChannels() const {
    std::lock_guard lock(channelsMutex_);
    return channels_;
}
std::shared_ptr<ReceiverEngine::Channel> ReceiverEngine::channel(int id) const {
    std::lock_guard lock(channelsMutex_);
    return validVfo(id) ? channels_[id] : nullptr;
}
bool ReceiverEngine::setNativeChannel(int id, std::shared_ptr<radio::NativeChannel> module) {
    auto c = channel(id);
    if (!c) return false;
    std::lock_guard lock(c->control);
    if (module && !c->enabled) return false;
    c->native.store(std::move(module));
    ++c->audioRevision;
    c->moduleFrom=++dspVersion_;
    return true;
}
std::shared_ptr<radio::NativeChannel> ReceiverEngine::nativeChannel(int id) const {
    auto c = channel(id); return c ? c->native.load() : nullptr;
}
void ReceiverEngine::requestProbe(int id, unsigned mask, ProbeTap tap, ZoomSettings zoom) {
    if (auto c = channel(id)) c->demod.probe().request(mask, tap, zoom);
}
ProbeReading ReceiverEngine::takeProbe(int id, ProbeTap tap) {
    if (appliedRf_.load()!=rfRevision_.load()) return {};
    if (auto c=channel(id); c && c->current()) return c->demod.probe().take(tap);
    return {};
}
double ReceiverEngine::audioLevelDb(int id) const {
    auto c = channel(id);
    return c && c->current() && appliedRf_.load()==rfRevision() ? c->demod.audioLevelDb() : -180.0;
}
bool ReceiverEngine::setChannelParams(int id, const DemodParams& params, double pan) {
    if (!validVfo(id) || id == 0 || !std::isfinite(pan)) return false;
    if (static_cast<unsigned>(params.mode) > static_cast<unsigned>(DemodMode::Plugin)
        || (params.mode==DemodMode::Plugin && !params.pluginMode.starts_with("X-"))
        || !std::isfinite(params.offsetHz) || !std::isfinite(params.bandwidthHz)
        || !std::isfinite(params.volume) || !std::isfinite(params.squelchDb) || params.bandwidthHz <= 0.0) {
        setError("附加 VFO 的频偏、带宽、音量和静噪必须为有效数值"); return false;
    }
    // The source publishes its negotiated rate before the DSP worker consumes its first block.
    const double rate = source_->streamSampleRate();
    const auto minimum=minimumBandwidth(demodModeName(params.mode),rate);
    DemodParams adjusted = params;
    adjusted.bandwidthHz = std::clamp(params.bandwidthHz, minimum, maximumBandwidth(rate));
    adjusted.volume = std::clamp(params.volume, 0.0, 1.0);
    double lower = adjusted.offsetHz - adjusted.bandwidthHz * 0.5;
    double upper = adjusted.offsetHz + adjusted.bandwidthHz * 0.5;
    if (adjusted.mode == DemodMode::Usb) { lower = adjusted.offsetHz; upper = lower + adjusted.bandwidthHz; }
    if (adjusted.mode == DemodMode::Lsb) { upper = adjusted.offsetHz; lower = upper - adjusted.bandwidthHz; }
    if (lower < -rate * 0.5 || upper > rate * 0.5) {
        setError("附加 VFO 的通带必须位于当前采样窗口内"); return false;
    }
    std::shared_ptr<Channel> c;
    {
        std::lock_guard lock(channelsMutex_);
        if (!channels_[id]) channels_[id] = std::make_shared<Channel>(rate, adjusted);
        c = channels_[id];
    }
    std::lock_guard control(c->control);
    auto before = c->demod.params();
    const auto previousVolume = std::exchange(before.volume, adjusted.volume);
    if (before != adjusted) ++c->audioRevision;
    c->demod.setParams(adjusted);
    c->weight = adjusted.volume;
    c->pan = std::clamp(pan, -1.0, 1.0);
    const std::string key = std::string("vfo_") + char('a' + id);
    if (before.mode != adjusted.mode || before.bandwidthHz != adjusted.bandwidthHz
        || before.offsetHz != adjusted.offsetHz || before.tunedHz != adjusted.tunedHz) {
        publishTuning(*c,before,adjusted);
        audioRecorder_.annotate(key + ".parameters", std::string(demodModeName(adjusted.mode)) + ",offset_hz="
            + std::to_string(adjusted.offsetHz) + ",bandwidth_hz=" + std::to_string(adjusted.bandwidthHz));
    }
    if (previousVolume != adjusted.volume)
        audioRecorder_.annotate(key + ".volume", std::to_string(adjusted.volume));
    return true;
}
void ReceiverEngine::enableChannel(int id, bool enabled, bool retainModule) {
    if (id <= 0) return;
    std::lock_guard routeLock(audioRouteMutex_);
    auto c = channel(id);
    if (!c) return;
    std::lock_guard control(c->control);
    if (c->enabled.exchange(enabled) == enabled) return;
    if (!enabled && recordingRoute_ == vfoRoute(id)) audioRecorder_.stop();
    if (!enabled && !retainModule) c->native.store(nullptr);
    ++c->revision; c->acceptFrom=++dspVersion_;
    audioRecorder_.annotate(std::string("vfo_") + char('a' + id) + ".enabled", enabled ? "true" : "false");
}
void ReceiverEngine::removeChannel(int id) {
    if (!validVfo(id) || id == 0) return;
    enableChannel(id, false);
    if (id > 1) {
        std::lock_guard lock(channelsMutex_);
        channels_[id].reset();
    }
}
bool ReceiverEngine::setDualCapture(std::shared_ptr<CoherentCapture> capture) {
    auto* hw=dynamic_cast<SoapySource*>(source_.get());
    if (!hw || hw->settings().frontend.referenceChannel<0) return false;
    hw->setDualCapture(std::move(capture));
    return true;
}
void ReceiverEngine::setIqTrigger(std::shared_ptr<IqTrigger> capture) {
    std::lock_guard dispatch(dispatchMutex_);
    iqTrigger_.swap(capture);
}
void ReceiverEngine::setBurstCapture(std::shared_ptr<BurstCapture> capture) {
    std::lock_guard dispatch(dispatchMutex_);
    burstCapture_.swap(capture);
}
void ReceiverEngine::setSpectrumConfig(const SpectrumConfig& config) {
    if (config.fftSize < 64 || config.fftSize > kMaxFftSize || (config.fftSize & (config.fftSize - 1)) != 0
        || !std::isfinite(config.smoothing) || !std::isfinite(config.decay)
        || !std::isfinite(config.overlapPercent) || config.overlapPercent < 0 || config.overlapPercent > kMaxFftOverlapPercent
        || !std::isfinite(config.maxFrameRate) || config.maxFrameRate < 0.0) {
        setError("FFT 点数必须是 64 至 4194304 的二次幂，平滑与更新速度必须有效"); return;
    }
    std::lock_guard lock(spectrumMutex_);
    if (config == spectrumConfig_) return;
    if (!spectrumConfig_.sameTransform(config)) {
        spectrumInput_.reset();
        spectrumGapSamples_ = 0; spectrumHasBase_=false;
        ++spectrumRevision_;
    }
    spectrumConfig_ = config;
}
bool ReceiverEngine::setPlaybackLoop(bool enabled) {
    return configureSource([&] { return source_->setPlaybackLoop(enabled); }, "当前信号源不支持循环回放");
}
bool ReceiverEngine::seek(double seconds) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active() || audioRecorder_.active()) {
        setError("请先停止 IQ 和音频录制，再跳转回放位置");
        return false;
    }
    if (durationSeconds() <= 0.0 || !std::isfinite(seconds)) return false;
    const bool wasRunning = running();
    stopStreams(false);
    const bool result = source_->seek(seconds);
    if (!result) setError(source_->lastError().empty() ? "回放定位失败" : source_->lastError());
    // start() resets FFT, channel filters and audio buffering at the new position.
    if (wasRunning) (void)start(audioEnabled_);
    return result;
}
bool ReceiverEngine::configureSource(const std::function<bool()>& action, const char* fallbackError) {
    try {
        SourceControlLock lock(sourceMutex_, sourceControlReady_, sourceControlsPending_,controlPeakNs_);
        const auto* hw=dynamic_cast<const SoapySource*>(source_.get());
        const auto before=hw ? hw->failedChanges() : 0;
        if (action()) return true;
        if (hw && hw->failedChanges()!=before) {
            invalidateRfHistory();
            if (!hw->isOpen()) running_.store(false,std::memory_order_release);
        }
        const auto detail = source_->lastError(); setError(detail.empty() ? fallbackError : detail);
    } catch (const std::exception& exception) { setError(exception.what()); }
    return false;
}
bool ReceiverEngine::setCenterFrequency(double hz,const SoapyRetune& request,const std::function<void(double)>& commit) {
    std::lock_guard lock(recordingControlMutex_);
    return configureSource([&] {
        auto* hw=dynamic_cast<SoapySource*>(source_.get());
        if (!(hw ? hw->retune(hz,request) : source_->setCenterFrequency(hz))) return false;
        // The next source read must see the corresponding channel parameters.
        invalidateRfHistory(Gap::Retune);
        if (commit) commit(hw ? hw->info().centerFrequency : hz);
        return true;
    }, "信号源不支持该中心频率");
}
bool ReceiverEngine::setGain(double db) {
    return configureSource([&] {
        if (!source_->setGain(db)) return false;
        invalidateRfHistory();
        return true;
    }, "信号源不支持增益设置");
}
bool ReceiverEngine::setNextPps(std::int64_t ns) {
    return configureSource([&]{auto* hw=dynamic_cast<SoapySource*>(source_.get());return !running() && hw && hw->setNextPps(ns);},"PPS 设时失败");
}
bool ReceiverEngine::setFrequencyCorrection(double ppm) {
    std::lock_guard lock(recordingControlMutex_);
    return configureSource([&] {
        if (!std::isfinite(ppm)) return false;
        if (ppm == sourcePpm_) return true;
        if (!source_->setFrequencyCorrection(ppm)) return false;
        if (const auto* hardware = dynamic_cast<const SoapySource*>(source_.get()))
            sourcePpm_ = hardware->settings().frequencyCorrection;
        else sourcePpm_ = ppm;
        invalidateRfHistory();
        return true;
    }, "信号源不支持频偏校正");
}
bool ReceiverEngine::setAutomaticGain(bool enabled) {
    return configureSource([&] {
        if (!source_->setAutomaticGain(enabled)) return false;
        invalidateRfHistory(); return true;
    }, "信号源不支持硬件 AGC");
}
bool ReceiverEngine::setDeviceAntenna(const std::string& antenna) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再切换天线接口"); return false; }
    return configureSource([&] {
        auto* hardware = dynamic_cast<SoapySource*>(source_.get());
        if (!hardware || !hardware->setAntenna(antenna)) return false;
        invalidateRfHistory();
        return true;
    }, "当前信号源不支持天线选择");
}
bool ReceiverEngine::setDeviceBandwidth(double hz) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再修改硬件带宽"); return false; }
    return configureSource([&] {
        auto* hardware = dynamic_cast<SoapySource*>(source_.get());
        if (!hardware || !hardware->setHardwareBandwidth(hz)) return false;
        invalidateRfHistory();
        return true;
    }, "当前信号源不支持硬件带宽设置");
}
bool ReceiverEngine::setDeviceGainStage(const std::string& name, double db) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再修改增益级"); return false; }
    return configureSource([&] {
        auto* hardware = dynamic_cast<SoapySource*>(source_.get());
        if (!hardware || !hardware->setGainStage(name, db)) return false;
        invalidateRfHistory(); return true;
    }, "当前信号源不支持分级增益");
}
bool ReceiverEngine::setDeviceOption(const std::string& key, const std::string& value) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再修改设备采样选项"); return false; }
    return configureSource([&] {
        auto* hardware = dynamic_cast<SoapySource*>(source_.get());
        if (!hardware || !hardware->setDeviceOption(key, value)) return false;
        invalidateRfHistory();
        return true;
    }, "当前信号源不支持此设备选项");
}
bool ReceiverEngine::setFrequencyShift(double hz) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再修改变频器频移"); return false; }
    return configureSource([&] {
        auto* hardware = dynamic_cast<SoapySource*>(source_.get());
        if (!hardware || !hardware->setFrequencyShift(hz)) return false;
        invalidateRfHistory();
        return true;
    }, "当前信号源不支持变频器频移");
}
bool ReceiverEngine::setInputCorrection(bool correctIq, bool invertSpectrum, bool removeDc) {
    std::lock_guard lock(recordingControlMutex_);
    SourceControlLock sourceLock(sourceMutex_, sourceControlReady_, sourceControlsPending_,controlPeakNs_);
    if (correctIq == correctIq_ && invertSpectrum == invertSpectrum_ && removeDc == removeDc_) return true;
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再修改 IQ 校正或反转频谱"); return false; }
    removeDc_ = removeDc; correctIq_ = correctIq; invertSpectrum_ = invertSpectrum;
    invalidateRfHistory();
    audioRecorder_.annotate("source.remove_dc", removeDc ? "true" : "false");
    audioRecorder_.annotate("source.iq_correction", correctIq ? "true" : "false");
    audioRecorder_.annotate("source.invert_spectrum", invertSpectrum ? "true" : "false");
    return true;
}
std::optional<SoapySourceSettings> ReceiverEngine::deviceSettings() {
    const auto* hardware = dynamic_cast<const SoapySource*>(source_.get());
    if (hardware == nullptr) return std::nullopt;
    SourceControlLock lock(sourceMutex_, sourceControlReady_, sourceControlsPending_,controlPeakNs_);
    if (!hardware->isOpen()) return std::nullopt;
    return hardware->settings();
}
void ReceiverEngine::setPreroll(unsigned seconds, AudioRoute route) {
    std::lock_guard control(recordingControlMutex_);
    std::lock_guard dispatch(dispatchMutex_);
    std::lock_guard audio(audioRouteMutex_);
    if (seconds!=preSeconds_) { iqPrefix_.clear(); iqPrefixSeconds_=0; }
    if (seconds!=preSeconds_ || preRoute_!=route) { audioPrefix_.clear(); audioPrefixSeconds_=0; audioPrefixAfter_=queuedDspFrames_; }
    preRoute_=route; preSeconds_=std::min(seconds,30u);
}
bool ReceiverEngine::startIqRecording(const std::filesystem::path& path,bool includeHistory,
                                      std::optional<int> missionVfo,std::uint64_t* historyStart) {
    std::lock_guard recordingLock(recordingControlMutex_);
    SourceControlLock lock(sourceMutex_, sourceControlReady_, sourceControlsPending_,controlPeakNs_);
    if (iqRecorder_.active()) { setError("已有 IQ 录制在进行"); return false; }
    if (!source_->ready()) { setError("信号源尚未收到数据，暂不能录制 IQ"); return false; }
    auto options = recordingOptions_;
    const auto source = source_->streamInfo();
    const auto target=channel(missionVfo.value_or(0));
    if (!target || !target->enabled) {setError("录制 VFO 不可用");return false;}
    const auto demod = target->demod.params();
    if (missionVfo) options.writeMetadata=true;
    // Snapshot the device under its lock and reserve the next dispatch boundary.
    options.iqProcessing = {correctIq_, invertSpectrum_, removeDc_};
    options.frequencyCorrectionPpm = sourcePpm_;
    options.sourceName = source.name;
    options.tunedFrequencyHz = source.centerFrequency + demod.offsetHz;
    options.demodulation = demodModeName(demod.mode);
    options.recordRfBlocks = true;
    std::lock_guard dispatch(dispatchMutex_);
    lock.release();
    const bool result = iqRecorder_.start(path, source.sampleRate, 2, source.centerFrequency, options,
        includeHistory ? iqPrefix_.take() : std::deque<HistoryBlock>{});
    iqPrefixSeconds_=iqPrefix_.seconds();
    if (result) {
        if (historyStart) {
            // Mark the same dispatch boundary that opens the recorder.
            surveyHistory_=true;
            if (!history_.enabled()) history_.enable(true);
            *historyStart=history_.cursor();
        }
        ++iqSession_;
    } else setError(iqRecorder_.lastError());
    return result;
}
bool ReceiverEngine::startAudioRecording(const std::filesystem::path& path, AudioRoute route,
                                         unsigned channels, WavEncoding encoding, bool onSquelch) {
    std::lock_guard lock(recordingControlMutex_);
    std::lock_guard routeLock(audioRouteMutex_);
    if (!source_->ready()) { setError("信号源尚未收到数据，暂不能录制音频"); return false; }
    if (audioRecorder_.active()) { setError("已有音频录制在进行"); return false; }
    const auto target = route == AudioRoute::Mix ? channels_[0] : channel(static_cast<int>(route));
    if (!target || !target->enabled) { setError("请先启用要录制的 VFO"); return false; }
    if (onSquelch && (route == AudioRoute::Mix || !target->demod.params().squelchEnabled)) {
        setError("按静噪录制需要选择一个已启用静噪的 VFO"); return false;
    }
    auto options = recordingOptions_;
    options.onSquelch = onSquelch;
    const auto source = source_->streamInfo();
    const auto b = secondaryDemodParams();
    const auto demod = target->demod.params();
    options.audioRoute = route == AudioRoute::Mix ? "mix" : vfoName(static_cast<int>(route));
    if (route == AudioRoute::Mix && secondaryEnabled()) {
        options.secondaryFrequencyHz = source.centerFrequency + b.offsetHz;
        options.secondaryDemodulation = demodModeName(b.mode);
    }
    recordingRoute_ = route;
    options.frequencyCorrectionPpm = sourcePpm_;
    options.sourceName = source.name;
    options.tunedFrequencyHz = source.centerFrequency + demod.offsetHz;
    options.demodulation = demodModeName(demod.mode);
    options.encoding = encoding;
    const bool result = audioRecorder_.start(path, kAudioSampleRate, channels,
        std::numeric_limits<double>::quiet_NaN(), options);
    if (result) ++audioSession_;
    else setError(audioRecorder_.lastError());
    if (result && !onSquelch && route==preRoute_) for (const auto& prefix:audioPrefix_.take())
        audioRecorder_.pushStereo(reinterpret_cast<const float*>(prefix.bytes.data()),prefix.bytes.size()/sizeof(float));
    audioPrefixSeconds_=audioPrefix_.seconds();
    return result;
}
void ReceiverEngine::setRecordingOptions(std::uint64_t segmentBytes, bool writeMetadata, WavEncoding iqEncoding) {
    std::lock_guard lock(recordingControlMutex_);
    recordingOptions_.encoding = iqEncoding;
    recordingOptions_.segmentBytes = segmentBytes;
    recordingOptions_.writeMetadata = writeMetadata;
}
void ReceiverEngine::stopIqRecording() {
    std::lock_guard lock(recordingControlMutex_);
    iqRecorder_.stop();
}
void ReceiverEngine::stopAudioRecording() {
    std::lock_guard lock(recordingControlMutex_);
    std::lock_guard routeLock(audioRouteMutex_);
    audioRecorder_.stop();
}
void ReceiverEngine::enableHistory(bool enabled) {
    std::lock_guard dispatch(dispatchMutex_);
    replayHistory_=enabled;
    if (!surveyHistory_) {history_.enable(enabled); historySeconds_=0;}
}
void ReceiverEngine::enableSurvey(bool enabled) {
    std::lock_guard dispatch(dispatchMutex_);
    surveyHistory_=enabled;
    if (!replayHistory_ && history_.enabled()!=enabled) {history_.enable(enabled); historySeconds_=0;}
}
double ReceiverEngine::historySeconds() { return historySeconds_.load(); }
IqHistory::Frozen ReceiverEngine::freezeHistory(std::size_t limit,std::uint64_t after) {
    std::lock_guard dispatch(dispatchMutex_);
    return history_.freeze(limit,after);
}
void ReceiverEngine::sourceLoop(std::stop_token stop) {
    try {
        // Use a fixed application read limit for hardware. USB transfers are
        // entirely driver-owned, including at low rates and after decimation.
        const auto* hardware=dynamic_cast<const SoapySource*>(source_.get());
        const auto blockSize = hardware ? kSourceBlock : std::clamp<std::size_t>(
            static_cast<std::size_t>(std::llround(source_->info().sampleRate * 0.020)), 16, kSourceBlock);
        std::uint64_t position=0,sequence=0,previousCount=0,utcPosition=0;
        std::optional<std::int64_t> liveAnchor;
        const bool playback=source_->playback();
        double lastRate=0,lastCenter=0;
        bool exact=true;
        SampleGap dspGap;
        std::optional<std::int64_t> previousStamp;
        auto lastDrops = source_->droppedSamples();
        auto lastOverflows = source_->overflowEvents();
        while (!stop.stop_requested() && running()) {
            std::ptrdiff_t count;
            {
                const auto waiting=std::chrono::steady_clock::now();
                std::unique_lock lock(sourceMutex_);
                sourceControlReady_.wait(lock, [&] {
                    return sourceControlsPending_.load(std::memory_order_acquire) == 0
                        || stop.stop_requested() || !running();
                });
                if (stop.stop_requested() || !running()) break;
                observeWait(readWaitPeakNs_,waiting);
                const auto version=dspVersion_.load(std::memory_order_acquire);
                auto block=iqBlocks_.writable(blockSize);
                count = source_->readBlock(block.data(), block.size());
                const auto inputNs=monotonicNs();
                if (count > static_cast<std::ptrdiff_t>(block.size()))
                    throw std::runtime_error("Source returned more samples than requested");
                const auto drops=source_->droppedSamples();
                const auto overflows=source_->overflowEvents();
                const auto marked=source_->lastReadGap();
                SampleGap boundary;
                if (marked) {
                    if (count>0) boundary=*marked;
                } else if (drops>lastDrops) boundary.add(Gap::LocalQueue,drops-lastDrops);
                if (overflows>lastOverflows) boundary.add(Gap::Device);
                lastDrops=drops; lastOverflows=overflows;
                if (count>0 && !stop.stop_requested() && running()) {
                    const auto size=static_cast<std::size_t>(count);
                    const auto rate=source_->streamSampleRate();
                    const double center=source_->lastReadCenterFrequency();
                    const auto stamp=source_->lastReadTimeNs();
                    if (!(rate>=1000 && rate<=kMaxSourceSampleRate) || !std::isfinite(center))
                        throw std::runtime_error("无效的输入块频率或采样率");
                    if (lastRate && rate!=lastRate) boundary.add(Gap::Rate,0);
                    if (lastRate && center!=lastCenter && !pendingRfGap_.has(Gap::Retune)) boundary.add(Gap::Retune,0);
                    if (lastRate==rate && previousStamp && stamp && !pendingRfGap_.has(Gap::Retune) && !boundary.has(Gap::Playback)) {
                        const auto delta=*stamp>=*previousStamp ? double(std::uint64_t(*stamp)-std::uint64_t(*previousStamp))
                            : -double(std::uint64_t(*previousStamp)-std::uint64_t(*stamp));
                        const auto missing=delta*rate/1.e9-previousCount;
                        if (std::abs(missing)>std::max(.6,rate*2.e-9)) {
                            // Do not count a clock-confirmed outage twice.
                            const bool measured=missing>0 && missing<rate*86400. && std::abs(missing-std::round(missing))<=std::max(.1,rate*2.e-9);
                            if (measured && !boundary.samples && !pendingRfGap_.samples) {
                                boundary.add(Gap::Clock,std::uint64_t(std::llround(missing)));
                                if (boundary.has(Gap::Device)) boundary.unknown=false;
                                if (pendingRfGap_.has(Gap::Device)) pendingRfGap_.unknown=false;
                            } else if (!measured || std::abs(missing-boundary.samples-pendingRfGap_.samples)>.6)
                                boundary.add(Gap::Clock);
                        }
                    }
                    previousStamp=stamp; previousCount=size; lastRate=rate; lastCenter=center;
                    if (boundary) {
                        pendingRfGap_.merge(boundary);
                        ++rfRevision_; resetRfConsumers();
                    }
                    auto gap=std::exchange(pendingRfGap_,{});
                    if (gap) {
                        ++iqGaps_;
                        constexpr auto controls=unsigned(Gap::Retune)|unsigned(Gap::Reconfigure)|unsigned(Gap::Rate);
                        if (const auto loss=gap.reasons & ~controls) noteLoss(loss);
                    }
                    position+=gap.samples;
                    if (gap.unknown) exact=false;
                    RfBlockState rf{center,sourcePpm_,stamp,position,++sequence,rfRevision_.load(),gap};
                    rf.processing={correctIq_,invertSpectrum_,removeDc_};
                    rf.indexExact=exact;rf.estimatedTuning=source_->tuneStatus().estimated;
                    if(playback) rf.playbackNs=std::llround(1.e9*std::max(0.,source_->positionSeconds()-size/rate));
                    if (!playback) {
                        if (!liveAnchor || gap) {
                            utcPosition=position;
                            liveAnchor=std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count()-std::llround(size*1.e9/rate);
                        }
                        rf.captureUtcNs=*liveAnchor+std::llround((position-utcPosition)*1.e9/rate);
                        rf.estimatedUtc=true;
                    }
                    if (const auto recorded=source_->lastRecordedState()) {
                        rf.estimatedTuning=recorded->estimatedTuning;
                        rf.captureUtcNs=recorded->captureUtcNs;rf.estimatedUtc=recorded->estimatedUtc;
                        rf.gainDb=recorded->gainDb; rf.automaticGain=recorded->automaticGain;
                        rf.ppm=recorded->ppm; rf.indexExact&=recorded->indexExact;
                    }
                    if (hardware) {
                        rf.automaticGain=hardware->settings().automaticGain;
                        if (hardware->capabilities().gainSupported && !rf.automaticGain) rf.gainDb=hardware->settings().gain;
                    }
                    position+=size;
                    std::lock_guard dispatch(dispatchMutex_);
                    lock.unlock();
                    // Rail hits must be detected before IQ correction or a channel
                    // filter can hide a clipped strong interferer elsewhere in the band.
                    const bool clipped=hardware && std::any_of(block.begin(),block.begin()+size,[](cf32 z) {
                        return !(std::abs(z.real())<.995f && std::abs(z.imag())<.995f);
                    });
                    iqCorrection_.process(block.data(),size,rate,rf.processing.correction,rf.processing.invertSpectrum,rf.processing.removeDc);
                    if (const auto seconds=preSeconds_.load(std::memory_order_relaxed)) {
                        iqPrefix_.append(block.data(),size,rate,seconds,rf);
                        iqPrefixSeconds_=iqPrefix_.seconds();
                    }
                    if (history_.enabled()) { history_.push(std::span(block).first(size),rate,center,rf); historySeconds_=history_.seconds(); }
                    if (feeds_ && feeds_->sharedIq) {
                        if (gap) feeds_->sharedIq->restart();
                        feeds_->sharedIq->publish(block.data(),size,rate,center);
                    }
                    if (feeds_) feeds_->iq.publish(block.data(),size,rate,center,rf,size,rate);
                    if (iqTrigger_) iqTrigger_->push(std::span(block).first(size),rate,rf);
                    if (burstCapture_) burstCapture_->push(std::span(block).first(size),rate,rf);
                    const auto batch=iqBlocks_.seal(size);
                    feedSpectrum(batch,rate,rf,inputNs);
                    // Recording sees the actual source block even if the DSP is congested.
                    if (iqRecorder_.active()) iqRecorder_.pushIq(block.data(),size,rf);
                    lastBlockUtcMs_=std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    lastBlockNs_=inputNs;
                    samplesRead_.fetch_add(size,std::memory_order_relaxed);
                    rf.gap.merge(dspGap);
                    if (blocks_.push(batch,{rf,rate,version,queuedDspFrames_,clipped,inputNs})) {
                        dspGap={};
                        queuedDspFrames_+=size;
                    } else {
                        noteLoss(unsigned(Gap::DspQueue));
                        dspGap.merge(gap); dspGap.add(Gap::DspQueue,size);
                        samplesDropped_.fetch_add(size,std::memory_order_relaxed);
                        std::lock_guard audio(audioRouteMutex_);
                        audioPrefix_.clear(); audioPrefixSeconds_=0; audioPrefixAfter_=queuedDspFrames_;
                    }
                } else if (boundary) {
                    // A driver overflow often arrives before the next readable block.
                    noteLoss(boundary.reasons);
                    pendingRfGap_.merge(boundary); ++rfRevision_; resetRfConsumers();
                }
            }
            if (stop.stop_requested() || !running()) break;
            if (count < 0) {
                const auto detail = source_->lastError(); setError(detail.empty() ? "信号源读取失败" : detail);
                running_.store(false, std::memory_order_release); break;
            }
            if (count == 0) {
                if (source_->endOfStream()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue;
            }
        }
    } catch (const std::exception& exception) {
        setError(std::string("信号源异常: ") + exception.what()); running_.store(false, std::memory_order_release);
    } catch (...) {
        setError("信号源发生未知异常"); running_.store(false, std::memory_order_release);
    }
    sourceFinished_.store(true, std::memory_order_release);
}
void ReceiverEngine::invalidateRfHistory(Gap cause) {
    rfBarrier_=++dspVersion_;
    pendingRfGap_.add(cause,0);
    ++rfRevision_; resetRfConsumers();
}
void ReceiverEngine::resetRfConsumers() {
    std::lock_guard dispatch(dispatchMutex_);
    resetSpectrumInput();
    iqCorrection_.reset();
    history_.reset(); historySeconds_=0;
    iqPrefix_.clear(); iqPrefixSeconds_=0;
    std::lock_guard audio(audioRouteMutex_);
    audioPrefix_.clear(); audioPrefixSeconds_=0;
    // Audio still in the DSP ring belongs to the old RF configuration.
    audioPrefixAfter_=queuedDspFrames_;
}
void ReceiverEngine::resetSpectrumInput() {
    const std::lock_guard lock(spectrumMutex_);
    spectrumInput_.reset();
    spectrumGapSamples_ = 0; spectrumHasBase_=false;
    ++spectrumRevision_;
}

void ReceiverEngine::feedSpectrum(const IqBlockPool::Block& samples, double rate, const RfBlockState& rf,std::int64_t inputNs) {
    const double center=rf.centerHz;
    {
        const std::lock_guard lock(spectrumMutex_);
        if (spectrumRate_ != rate || spectrumCenter_ != center) {
            spectrumRate_ = rate;
            spectrumCenter_ = center;
            spectrumGapSamples_ = 0;
            spectrumInput_.reset();
            ++spectrumRevision_;
        }
        if (!spectrumHasBase_ || spectrumRfRevision_!=rf.revision) {
            spectrumRfRevision_=rf.revision;
            spectrumHasBase_=true;
            spectrumFirstGap_=bool(rf.gap);
            spectrumUnknown_=rf.gap.unknown || rf.gap.has(Gap::Rate);
            if (spectrumUnknown_) ++spectrumEpoch_;
            spectrumBase_=rf.sourceIndex.value_or(0);
        }
        if (!spectrumInput_.push(samples,inputNs)) {
            const auto dropped = spectrumInput_.readAvailable();
            noteLoss(unsigned(Gap::Display));
            spectrumGapSamples_ += dropped;
            spectrumQueueDropped_.fetch_add(dropped, std::memory_order_relaxed);
            spectrumInput_.reset();
            if (!spectrumInput_.push(samples,inputNs)) throw std::logic_error("Invalid spectrum block");
        }
    }
    spectrumWake_.notify_one();
}

double ReceiverEngine::measuredFftFps() const {
    const double fps = fftFps_.load(std::memory_order_acquire);
    if (!(fps > 0.)) return 0.;
    // Expire stale readings even if the input stops waking the spectrum worker.
    // Allow two full frame intervals for transforms slower than the stats timer.
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return now - fftMeasuredAt_.load(std::memory_order_relaxed) <= std::max(1.5, 2. / fps) ? fps : 0.;
}

void ReceiverEngine::spectrumLoop(std::stop_token stop) {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    try {
        WorkerLoadWindow load;
        std::optional<SpectrumEngine> spectrum;
        using Clock = std::chrono::steady_clock;
        std::optional<Clock::time_point> fpsStart;
        std::uint64_t frameIntervals = 0;
        std::uint64_t previousRevision = 0;
        bool missing=false, unknown=false;
        while (!stop.stop_requested()) {
            SpectrumConfig config;
            std::uint64_t revision;
            double rate, center;
            IqBlockPool::Block batch;
            std::uint64_t gapSamples, base, rfRevision, epoch;
            std::int64_t inputNs;
            std::size_t backlog;
            std::chrono::steady_clock::time_point began;
            {
                std::unique_lock lock(spectrumMutex_);
                if (!spectrumWake_.wait(lock, stop, [&] {
                        return spectrumInput_.readAvailable() > 0 || spectrumInputFinished_;
                    })) break;
                began = std::chrono::steady_clock::now();
                batch=spectrumInput_.pop(inputNs);
                if (batch.samples().empty()) break;
                rate = spectrumRate_;
                center = spectrumCenter_;
                config = spectrumConfig_;
                revision = spectrumRevision_;
                base=spectrumBase_; rfRevision=spectrumRfRevision_; epoch=spectrumEpoch_;
                if (previousRevision!=revision) { missing=spectrumFirstGap_; unknown=spectrumUnknown_; }
                gapSamples = std::exchange(spectrumGapSamples_, 0);
                backlog = spectrumInput_.readAvailable();
            }
            const auto block=batch.samples();
            const auto count=block.size();
            LoadGuard guard; guard.level=displayGuard_.load(std::memory_order_relaxed);
            config.maxFrameRate=guard.fps(config.maxFrameRate);
            if (guard.level) config.overlapPercent=0;
            const bool rebuild = !spectrum || spectrum->sampleRate() != rate || !spectrum->config().sameTransform(config);
            // Retuning must discard old IQ, but the worker still delivers frames
            // during a scan. Keep counting them across RF changes and gaps.
            if (rebuild || spectrum->config().maxFrameRate != config.maxFrameRate
                || spectrum->config().overlapPercent != config.overlapPercent) {
                fpsStart.reset();
                frameIntervals = 0;
                fftFps_.store(0.0, std::memory_order_relaxed);
            }
            if (rebuild) {
                spectrum.reset();
                spectrum.emplace(rate, config);
            } else {
                if (previousRevision != revision) spectrum->restart();
                if (spectrum->config() != config) spectrum->updateDisplay(config);
            }
            if (gapSamples != 0) { spectrum->discardPartial(gapSamples); missing=true; }
            previousRevision = revision;
            // A single USB transfer can deliver tens of milliseconds of IQ at
            // once. Absorb normal batching before shedding windows. Under load
            // return to the short backlog threshold to protect audio latency.
            const auto minBacklog = 4 * kSourceBlock;
            const auto limit = guard.level ? minBacklog : std::clamp(
                static_cast<std::size_t>(rate * .064), minBacklog, spectrumInput_.capacity() / 4);
            if (backlog >= limit && static_cast<double>(backlog) >= spectrum->hopSamples()) {
                const auto skipped = spectrum->processOwned(block.data(), count, {});
                skippedFftWindows_.fetch_add(skipped, std::memory_order_relaxed);
                if (skipped) { missing=true; noteLoss(fftSkipped); }
            } else {
                spectrum->processOwned(block.data(), count, [&](SpectrumFrameLease frame) {
                    if (stop.stop_requested()) return;
                    {
                        std::lock_guard lock(spectrumMutex_);
                        if (revision != spectrumRevision_) return;
                    }
                    frame->inputNs=inputNs;
                    frame->timing=timing_;
                    if (inputNs) timing_->published.observe(inputNs);
                    frame->centerFrequency = center;
                    frame->sampleStart+=base; frame->sampleEnd+=base;
                    frame->rfRevision=rfRevision; frame->timeEpoch=epoch;
                    frame->gapBefore=std::exchange(missing,false);
                    frame->timingUnknown=std::exchange(unknown,false);
                    // Measure complete inter-frame intervals. A 4M window can
                    // take seconds, much longer than the DSP load sampling period.
                    const auto now = Clock::now();
                    if (fpsStart) {
                        ++frameIntervals;
                        const double seconds = std::chrono::duration<double>(now - *fpsStart).count();
                        if (seconds >= 0.5) {
                            fftMeasuredAt_.store(std::chrono::duration<double>(now.time_since_epoch()).count(),
                                                 std::memory_order_relaxed);
                            fftFps_.store(frameIntervals / seconds, std::memory_order_release);
                            fpsStart = now;
                            frameIntervals = 0;
                        }
                    } else fpsStart = now;
                    spectrumFrames_.fetch_add(1, std::memory_order_relaxed);
                    FrameCallback callback;
                    { std::lock_guard lock(callbackMutex_); callback = frameCallback_; }
                    if (callback) callback(std::move(frame));
                });
            }
            gpuFft_.store(spectrum->usingGpu(), std::memory_order_relaxed);
            fftWorkers_.store(spectrum->fftWorkers(),std::memory_order_relaxed);
            load.record(began,fftLoad_);
        }
    } catch (const std::exception& exception) {
        setError(std::string("频谱处理失败: ") + exception.what());
    }
    {
        std::lock_guard lock(spectrumMutex_);
        spectrumWorkerFinished_ = true;
    }
    spectrumWake_.notify_all();
}

void ReceiverEngine::dspLoop(std::stop_token stop) {
    bool eof=false;
#ifdef _WIN32
    AudioWorkerPriority priority(audioEnabled_);
#endif
    try {
        std::vector<float> audio, mono, side;
        const auto& kernels = detail::streamKernels();
        WorkerLoadWindow load;
        bool previousPluginsEnabled = false, decodersWereEnabled = false;
        std::array<ProbeFormat, kMaxVfos> decoderFormats{};
        std::array<std::string,kMaxVfos> previousPluginMode;
        std::array<std::shared_ptr<Channel>, kMaxVfos> previous{};
        std::unique_ptr<AnalysisBank> sharedBank;
        std::array<std::vector<cf32>, AnalysisBank::maxBins> subbands;
        std::array<BankChannel,kMaxVfos> lastLayout{};
        BankPlan plan;
        double layoutRate=0;
        std::array<int,kMaxVfos> previousBin;
        previousBin.fill(-1);
        double bankRate = 0, bankCenter = 0;
        AudioStreamBus audioBus(analysis_.get(), capture_.get());
        std::array<unsigned,kMaxVfos> previousAudioRevision{};
        std::array<std::pair<float,float>,kMaxVfos> previousMix{};
        LoadGuard guard;
        std::uint64_t previousLoss=0;
        bool congested=false;
        std::array<ProbeFormat,kMaxVfos> audioFormats{};
        std::uint64_t lastRevision=0, lastSequence=0;
        SampleGap retired;
        double holdSeconds=0,clipSeconds=0;
        while (!stop.stop_requested()) {
            DspBlock tag{};
            const auto batch=blocks_.pop(tag);
            const auto block=batch.samples();
            if (block.empty()) {
                if (sourceFinished_.load(std::memory_order_acquire) && !blocks_.readAvailable()) {eof=running();break;}
                std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue;
            }
            const auto count=block.size();
            const auto obsolete=[&]{return tag.version<rfBarrier_.load(std::memory_order_acquire);};
            const auto retire=[&]{
                staleIq_.fetch_add(count,std::memory_order_relaxed);
                retired.merge(tag.rf.gap); retired.add(Gap::DspQueue,count);
            };
            if (obsolete()) { retire(); continue; }
            const auto began=std::chrono::steady_clock::now();
            const auto rate=tag.rate,center=tag.rf.centerHz;
            const bool decode=plugins_ && pluginsEnabled();
            const auto blockStart=tag.first;
            auto live=snapshotChannels();
            std::array<DemodParams,kMaxVfos> requests;
            std::array<unsigned,kMaxVfos> revisions{}, audioRevisions{};
            std::array<std::shared_ptr<radio::NativeChannel>,kMaxVfos> modules;
            std::array<int,kMaxVfos> bin;
            bin.fill(-1);
            std::array<BankChannel,kMaxVfos> layout{};
            for (int id = 0; id < kMaxVfos; ++id) {
                const auto c=live[id];
                if (!c) continue;
                {
                    std::lock_guard control(c->control);
                    if (!c->enabled || tag.version<c->acceptFrom) { live[id].reset(); continue; }
                    revisions[id]=c->revision;
                    audioRevisions[id]=c->audioRevision;
                    requests[id]=c->demod.params();
                    auto& steps=c->dopplerSteps;
                    while (!steps.empty() && tag.version>=steps.front().version) steps.pop_front();
                    if (!steps.empty()) requests[id].offsetHz=steps.front().priorOffset;
                    if (tag.version>=c->moduleFrom) modules[id]=c->native.load();
                }
                auto& p=requests[id];
                p.tunedHz=center+p.offsetHz;
                if (p.mode != DemodMode::Am && p.mode != DemodMode::Nfm && p.mode != DemodMode::Cw && p.mode != DemodMode::Dsb) continue;
                if (p.noiseBlanker || p.snrSquelch) continue;
                layout[id]={p.offsetHz,p.bandwidthHz};
            }
            // LO/rate changes retire the entire run. A changed VFO waits for
            // its next block without interrupting decoders on other channels.
            if (obsolete() || std::none_of(live.begin(),live.end(),[](auto& c){return bool(c);})) {
                retire(); continue;
            }
            tag.rf.gap.merge(std::exchange(retired,{}));
            const bool discontinuity=tag.rf.gap || (lastRevision && lastRevision!=tag.rf.revision)
                || (lastSequence && tag.rf.sequence!=lastSequence+1);
            if (tag.clipped || discontinuity) {
                if (tag.clipped) clipSeconds=.5;
                holdSeconds=.5;
                for (auto& c:live) if (c) c->demod.powerWindow().interrupt(tag.clipped);
            } else {
                holdSeconds-=count/rate;clipSeconds-=count/rate;
            }
            calibrationHold_=holdSeconds>0;adcOverload_=clipSeconds>0;
            if (discontinuity) {
                ++dspResets_; sharedBank.reset(); previousBin.fill(-1);
                previous.fill({}); decoderFormats={}; audioFormats={}; previousPluginMode={};
                previousPluginsEnabled=decodersWereEnabled=false;
                if (plugins_) plugins_->reset();
                for (auto& c:live) if (c) {
                    c->applied=0; c->published=0; c->pending.clear(); c->bus.clear();
                    if (auto module=c->native.load()) module->discontinuity();
                }
                {
                    std::lock_guard lock(effectMutex_);
                    if (effect_) effect_->discontinuity();
                    for (auto& effect:channelEffects_) if (effect) effect->discontinuity();
                }
                audioOutput_.discardBuffered();
                for (auto& endpoint:vfoOutputs_) if (endpoint) endpoint->discardBuffered();
            }
            audioBus.begin(discontinuity);
            lastRevision=tag.rf.revision; lastSequence=tag.rf.sequence;
            if (layoutRate!=rate || lastLayout!=layout) {
                plan=AnalysisBank::select(rate,layout);
                layoutRate=rate;
                lastLayout=layout;
            }
            if (plan.bins) {
                if (!sharedBank || bankRate != rate || bankCenter != center ||
                    sharedBank->channels()!=plan.bins || sharedBank->hop()!=plan.hop()) {
                    sharedBank = std::make_unique<AnalysisBank>(plan.bins,plan.oversampling); bankRate = rate; bankCenter = center;
                    previousBin.fill(-1);
                }
                std::array<int,kMaxVfos> used{};
                int usedCount=0;
                for (int id=0;id<kMaxVfos;++id) {
                    const auto b=bin[id]=AnalysisBank::channelBin(layout[id].offset,layout[id].width,rate,plan.bins,plan.oversampling);
                    if (b<0 || std::find(used.begin(),used.begin()+usedCount,b)!=used.begin()+usedCount) continue;
                    used[usedCount++]=b;
                    subbands[b].clear();
                    subbands[b].reserve(count/plan.hop()+1);
                }
                sharedBank->process(block, [&](const auto& group) {
                    for (int i=0;i<usedCount;++i) subbands[used[i]].push_back(group[used[i]]);
                });
            } else { bin.fill(-1); sharedBank.reset(); }
            bankChannels_.store(plan.eligible,std::memory_order_relaxed);
            bankBins_.store(plan.bins,std::memory_order_relaxed);
            bankOversampling_.store(plan.bins ? plan.oversampling : 0,std::memory_order_relaxed);
            bool resetMix = false, raw = false, builtinAgc = false;
            for (int id = 0; id < kMaxVfos; ++id) {
                auto& c = live[id];
                if (c != previous[id]) resetMix = true;
                if (!c) {
                    if (plugins_ && previous[id]) plugins_->resetChannel(id);
                    continue;
                }
                const auto revision=revisions[id];
                const double inputRate = bin[id] >= 0 ? rate / plan.hop() : rate;
                const bool resetChannel = revision != c->applied || c->demod.sourceRate() != inputRate || previousBin[id] != bin[id];
                if (resetChannel) {
                    c->demod.setSourceRate(inputRate);
                    c->demod.reset();
                    c->applied = revision;
                    resetMix = true;
                }
                previousBin[id] = bin[id];
                auto& request = requests[id];
                c->demod.setPluginHost(decode || request.mode==DemodMode::Plugin ? plugins_ : nullptr,id);
                const double pluginRate=bin[id]>=0 ? inputRate : rate;
                const ProbeFormat keyed{pluginRate,request.tunedHz,request.bandwidthHz,request.offsetHz,static_cast<int>(request.mode)};
                if (plugins_ && (decode || request.mode==DemodMode::Plugin) && (decode!=decodersWereEnabled || c!=previous[id] || keyed!=decoderFormats[id] || request.pluginMode!=previousPluginMode[id])) plugins_->resetChannel(id);
                decoderFormats[id]=keyed; previousPluginMode[id]=request.pluginMode;
                if (bin[id] >= 0) {
                    const int signedBin = bin[id] < plan.bins / 2 ? bin[id] : bin[id] - plan.bins;
                    request.offsetHz -= signedBin * (rate/plan.bins);
                    const auto& subband = subbands[bin[id]];
                    c->demod.processStereo(subband.data(), subband.size(), c->bus, request, audioBus.tapsFor(id));
                } else c->demod.processStereo(block.data(), count, c->bus, request, audioBus.tapsFor(id));
                if (obsolete()) break;
                bool decodedAudio = false;
                if (revision!=c->revision.load()) { c.reset(); resetMix=true; continue; }
                if (auto& module=modules[id]; module && module==c->native.load()) {
                    const auto& p = c->demod.processedParams();
                    const double shift = ifCenterShift(demodModeName(p.mode), p.bandwidthHz);
                    // Optional codecs must never stop the other VFOs. A bad
                    // instance stays muted until the next discontinuity/remount.
                    if (!module->failed()) {
                        try {
                            module->feed(c->demod.processedIf(),c->demod.channelRate(),p.tunedHz+shift,p.bandwidthHz,tag.rf);
                            decodedAudio=module->renderSpeech(c->bus);
                        } catch (const std::exception& e) {module->fail(e.what());}
                          catch (...) {module->fail("未知错误");}
                    }
                    if (module->failed()) {
                        std::fill(c->bus.begin(),c->bus.end(),0.f);
                        decodedAudio=true;
                    }
                }
                if (decode) {
                    const auto& p = c->demod.processedParams();
                    const ProbeFormat format{c->demod.channelRate(), p.tunedHz, p.bandwidthHz, p.offsetHz, static_cast<int>(p.mode)};

                    const auto& iq = c->demod.processedIf();
                    plugins_->processChannel({sizeof(sdrx_channel_block), static_cast<unsigned>(id), p.mode==DemodMode::Plugin ? p.pluginMode.c_str() : demodModeName(p.mode), format.rate,
                                             p.tunedHz, p.bandwidthHz, reinterpret_cast<const float*>(iq.data()), static_cast<unsigned>(iq.size())});
                }

                const bool rawBus = !decodedAudio && c->demod.processedMode() == DemodMode::Raw;
                if (!rawBus && !c->bus.empty() && (effectMask_.load(std::memory_order_relaxed) & (1u << id))) {
                    std::lock_guard lock(effectMutex_);
                    if (auto& effect = channelEffects_[id]; effect && !effect->process(c->bus)) {
                        effect->setBypassed(true);
                        setError("VFO " + vfoName(id) + ": VST3 处理失败，已旁路");
                    }
                }
                raw |= rawBus;
                audioBus.channel(id, c->bus, rawBus, decodedAudio,
                                 resetChannel || c != previous[id] || audioRevisions[id] != previousAudioRevision[id]);
                previousAudioRevision[id] = audioRevisions[id];
                builtinAgc |= c->demod.processedAgc();
            }
            if (obsolete()) { retire(); continue; }
            for (int id=0;id<kMaxVfos;++id) if (live[id]) live[id]->published=revisions[id];
            appliedRf_.store(tag.rf.revision,std::memory_order_release);
            decodersWereEnabled = decode;
            previous = live;
            // Carry fractional decimator output across blocks on each 48 kHz bus.
            std::size_t samples = std::numeric_limits<std::size_t>::max();
            float totalWeight = 0.0f;
            for (const auto& c : live) if (c) {
                if (resetMix) c->pending.clear();
                samples = std::min(samples, c->pending.size() + c->bus.size());
            }
            if (samples == std::numeric_limits<std::size_t>::max()) samples = 0;
            audio.assign(samples, 0.0f);
            bool mixGap = false, mixGainChanged = false;
            for (int id = 0; id < kMaxVfos; ++id) if (const auto& c = live[id]) {
                const float weight = static_cast<float>(c->weight.load());
                const float pan = static_cast<float>(c->pan.load());
                const float left = weight * (1.0f - std::max(0.0f, pan));
                const float right = weight * (1.0f + std::min(0.0f, pan));
                const std::pair gains{left, right};
                mixGainChanged |= std::exchange(previousMix[id], gains) != gains;
                totalWeight += weight;
                if (auto lost = c->pending.mix(c->bus, audio, left, right)) {
                    mixGap = true;
                    noteLoss(mixLoss);
                    mixDroppedFrames_.fetch_add(lost, std::memory_order_relaxed);
                }
            }
            if (totalWeight > 1.0f) kernels.scale(audio.data(), samples, 1.0f/totalWeight);
            if (!audio.empty()) {
                const bool enabled = plugins_ && pluginsEnabled() && !raw;
                if (enabled) {
                    if (!previousPluginsEnabled) plugins_->resetAudio();
                    const auto frames = audio.size() / 2;
                    mono.resize(frames);
                    side.resize(frames);
                    kernels.split(audio.data(), mono.data(), side.data(), frames);
                    kernels.matrix(mono.data(), side.data(), frames);
                    kernels.scale(mono.data(), frames, 0.5f);
                    kernels.scale(side.data(), frames, 0.5f);
                    // The plugin ABI owns one mono state. Process the center once
                    // and retain the stereo difference, avoiding interchannel state
                    // contamination from calling that same instance twice.
                    if (plugins_->processAudio(mono.data(), frames, builtinAgc)) {
                        kernels.matrix(mono.data(), side.data(), frames);
                        kernels.pack(mono.data(), side.data(), audio.data(), frames);
                    }
                }
                previousPluginsEnabled = enabled;
                if (!raw) {
                    std::lock_guard lock(effectMutex_);
                    if (effect_ && !effect_->process(audio)) {
                        // The controller owns the plugin until explicit unload on the UI thread.
                        effect_.reset();
                        setError("VST3 处理失败，已旁路音效");
                    }
                }
            }
            if (obsolete()) { retire(); continue; }
            // Every output bus shares the same finite-value and level limits.
            const auto clean = [&kernels](std::vector<float>& bus) {
                kernels.monitor(bus.data(), bus.size(), 1, 0, 0);
            };
            clean(audio);
            const auto monitorRoute = monitorRoute_.load(std::memory_order_acquire);
            for (const auto& c : live) if (c) clean(c->bus);
            const auto gain=float(masterVolume_.load(std::memory_order_acquire));
            const auto pan=float(monitorBalance_.load(std::memory_order_relaxed));
            for (int id=0;id<kMaxVfos;++id) if (live[id] && vfoOutputEnabled_[id].load(std::memory_order_relaxed)) {
                const auto bus=audioBus.route(vfoRoute(id));
                side.assign(bus.begin(),bus.end());
                for (auto& v:side) v=std::clamp(v*gain,-1.f,1.f);
                auto written=vfoOutputs_[id]->push(side.data(),side.size(),tag.inputNs);
                if (written<side.size()) noteLoss(audioFull);
                audioDropped_.fetch_add((side.size()-written)/2,std::memory_order_relaxed);
            }
            const auto record = [&](const AudioStreamBus& buses) {
                if (!audioRecorder_.active() && !preSeconds_.load(std::memory_order_relaxed)) return;
                std::lock_guard routeLock(audioRouteMutex_);
                bool changed=resetMix;
                for (int id=0;id<kMaxVfos;++id) if (live[id]) {
                    const auto& p=live[id]->demod.processedParams();
                    const ProbeFormat fmt{rate,p.tunedHz,p.bandwidthHz,p.offsetHz,static_cast<int>(p.mode)};
                    if (fmt!=audioFormats[id] && (preRoute_==AudioRoute::Mix || int(preRoute_)==id)) changed=true;
                    audioFormats[id]=fmt;
                }
                if (changed) audioPrefix_.clear();
                const auto prefix = buses.route(preRoute_);
                if (!prefix.empty() && blockStart>=audioPrefixAfter_)
                    audioPrefix_.append(prefix.data(),prefix.size()/2,kAudioSampleRate,preSeconds_.load());
                audioPrefixSeconds_=audioPrefix_.seconds();
                if (!audioRecorder_.active()) return;
                const auto bus = buses.route(recordingRoute_);
                if (recordingRoute_ == AudioRoute::Mix) audioRecorder_.pushStereo(bus.data(), bus.size());
                else if (const auto& c = live[static_cast<int>(recordingRoute_)]; c && c == channel(static_cast<int>(recordingRoute_)) && c->enabled) {
                    audioRecorder_.pushGatedStereo(bus.data(), bus.size(), c->demod.squelchOpen());
                }
            };
            const auto network = [&](AudioStreamBus::Pcm pcm) {
                if (feeds_) feeds_->audio.publish(pcm.data(),pcm.size()/2,kAudioSampleRate,0,tag.rf,count,rate);
            };
            const auto playback = [&](AudioStreamBus::Pcm pcm) {
                if (!pcm.empty() && audioEnabled_ && audioOutput_.running()) {
                    const auto written = audioOutput_.push(pcm.data(), pcm.size(),tag.inputNs);
                    if (written < pcm.size()) {
                        noteLoss(audioFull);
                        audioDropped_.fetch_add((pcm.size() - written) / 2, std::memory_order_relaxed);
                    }
                }
            };
            audioBus.publish(audio, monitorRoute, gain, pan, resetMix || mixGap || mixGainChanged,
                             tag.clipped, record, network, playback);
            congested |= blocks_.readAvailable() >= (1u<<17);
            if (load.record(began, dspLoad_) > 0.0) {
                const auto loss=samplesDropped_.load()+audioDropped_.load()+source_->droppedSamples()+source_->overflowEvents()
                    +spectrumQueueDropped_.load()+mixDroppedFrames_.load()+audioOutput_.underruns();
                guard.observe(congested || loss!=previousLoss || dspLoad_.load()>87 || fftLoad_.load()>90);
                previousLoss=loss; congested=false; displayGuard_=guard.level;
            }
        }
    } catch (const std::exception& exception) { setError(std::string("DSP 异常: ") + exception.what()); }
      catch (...) { setError("DSP 发生未知异常"); }
    {
        std::unique_lock lock(spectrumMutex_);
        spectrumInputFinished_ = true;
        spectrumWake_.notify_all();
        spectrumWake_.wait(lock, stop, [this] { return spectrumWorkerFinished_; });
    }
    for (auto& c:snapshotChannels()) if (c) if (auto module=c->native.load()) {
        try {
            if (eof && !stop.stop_requested()) module->finish(stop);
            else module->cancel();
        } catch (const std::exception& e) {setError(std::string("解码器收尾失败 · ")+e.what());}
          catch (...) {setError("解码器收尾失败");}
    }
    running_.store(false, std::memory_order_release);
    source_->requestStop();
    sourceControlReady_.notify_all();
    audioOutput_.stop();
    for (auto& endpoint:vfoOutputs_) if (endpoint) endpoint->stop();
    stoppedNs_=monotonicNs();
    // On natural EOF/error, finalize recordings without joining from a worker.
    // Explicit Stop/Seek leaves this to stopStreams(), which knows whether to preserve them.
    if (!stop.stop_requested()) { iqRecorder_.finish(); audioRecorder_.finish(); }
}
bool ReceiverEngine::beginPowerWindow(int id) {
    const auto c=channel(id);
    if (!c || !running() || !c->enabled || adcOverload_) return false;
    c->demod.powerWindow().begin();return true;
}
void ReceiverEngine::cancelPowerWindow(int id) {
    if (auto c=channel(id)) c->demod.powerWindow().interrupt();
}
PowerSample ReceiverEngine::powerSample(int id) const {
    if (auto c=channel(id)) return c->demod.powerWindow().result();
    PowerSample result;result.interrupted=true;return result;
}
void ReceiverEngine::noteLoss(unsigned reason) {
    // One atomic keeps the timestamp paired with its cause across three workers.
    const auto us=std::uint64_t(std::max<std::int64_t>(0,monotonicNs()-startedNs_.load())/1000);
    const auto event=(us<<16)|(reason&0xffffu);
    auto old=lastLoss_.load(std::memory_order_relaxed);
    while ((old>>16)<=us && !lastLoss_.compare_exchange_weak(old,event,std::memory_order_relaxed)) {}
}
EngineStats ReceiverEngine::stats() const {
    EngineStats result;
    result.receiverId=receiverId_;
    result.running = running();
    if (const auto received=lastBlockNs_.load()) {
        result.lastBlockAgeMs=double(monotonicNs()-received)*1.e-6;
        result.lastBlockUtcMs=lastBlockUtcMs_;
    }
    const auto start=startedNs_.load(),stop=stoppedNs_.load();
    if (start) result.elapsedSeconds=double((stop ? stop:monotonicNs())-start)*1.e-9;
    if (timing_) {
        result.fftPublication=timing_->published.stats();
        result.presentation=timing_->presented.stats();
        if (result.running) result.spectrumCadence=timing_->presented.recentCadence();
    }
    result.fftResources=Fft::resources();result.fftWorkers=fftWorkers_;
    result.idleSpectrumBytes=SpectrumFramePool::idleBytes();
    result.calibrationHold=calibrationHold_;result.adcOverload=adcOverload_;
    result.bankChannels = bankChannels_.load(std::memory_order_relaxed);
    result.bankBins = bankBins_.load(std::memory_order_relaxed);
    result.bankOversampling = bankOversampling_.load(std::memory_order_relaxed);
    result.gpuFft = gpuFft_.load(std::memory_order_relaxed);
    result.displayGuard=displayGuard_; result.iqPrerollSeconds=iqPrefixSeconds_; result.audioPrerollSeconds=audioPrefixSeconds_;
    result.audioRunning = audioOutput_.running();
    result.sourceReady = result.running && source_->ready();
    result.source = source_->streamInfo();
    result.sourceControlPeakMs=controlPeakNs_.load()*1.e-6;result.sourceReadWaitPeakMs=readWaitPeakNs_.load()*1.e-6;
    result.samplesRead = samplesRead_.load(std::memory_order_relaxed);
    result.samplesDropped = samplesDropped_.load(std::memory_order_relaxed) + source_->droppedSamples();
    result.sourceOverflows = source_->overflowEvents();
    result.inputLoss = source_->inputLoss();result.tuning=source_->tuneStatus();
    result.rfRevision=rfRevision_; result.dspResets=dspResets_; result.staleIq=staleIq_; result.iqGapCount=iqGaps_;
    result.spectrumFrames = spectrumFrames_.load(std::memory_order_relaxed);
    result.skippedFftWindows = skippedFftWindows_.load(std::memory_order_relaxed);
    result.audioDropped = audioDropped_.load(std::memory_order_relaxed);
    result.mixDroppedFrames = mixDroppedFrames_.load(std::memory_order_relaxed);
    result.spectrumQueueDropped = spectrumQueueDropped_.load(std::memory_order_relaxed);
    result.audioUnderruns = audioOutput_.underruns();
    if (audioEnabled_) result.monitor=audioOutput_.monitorStats();
    else result.audioUnderruns=0;
    for (std::size_t i=0;i<vfoOutputs_.size();++i)
        if (vfoOutputs_[i]) result.vfoMonitors[i]=vfoOutputs_[i]->monitorStats();
    result.dspLoadPercent = result.running ? dspLoad_.load(std::memory_order_relaxed) : 0.0;
    result.fftLoadPercent = result.running ? fftLoad_.load(std::memory_order_relaxed) : 0.0;
    result.fftFps = result.running ? measuredFftFps() : 0.0;
    result.ringFillPercent = std::min(100.0, static_cast<double>(blocks_.readAvailable()) / blocks_.capacity() * 100.0);
    result.audioBufferMs = result.monitor.bufferMs;
    if (result.running && result.source.sampleRate>0) {
        result.dspHeadroomMs=blocks_.writeAvailable()*1000./result.source.sampleRate;
        result.spectrumHeadroomMs=spectrumInput_.writeAvailable()*1000./result.source.sampleRate;
    }
    const auto live = snapshotChannels();
    const bool current=appliedRf_.load()==result.rfRevision;
    if (current && live[0]->current()) {
        const auto& primary=live[0]->demod;
        result.channelPowerDb=primary.channelPowerDb(); result.squelchOpen=primary.squelchOpen();
        result.stereoLocked=primary.stereoLocked(); result.stereoBlend=primary.stereoBlend();
        result.rds=primary.rdsStatus(); result.classification=primary.classification();
    }
    for (int id=0;id<kMaxVfos;++id) if (const auto& c=live[id]; c && c->enabled) {
        result.channels[id].receiving=true;
        if (current && c->current())
            result.channels[id]={true,c->demod.squelchOpen(),c->demod.referencePowerDb(),c->demod.channelPowerDb(),c->demod.squelchSnrDb(),c->demod.classification()};
    }
    result.audioGateOpen = audioRecorder_.gateOpen();
    result.secondaryEnabled = result.channels[1].receiving;
    result.secondaryPowerDb = result.channels[1].powerDb;
    result.secondarySquelchOpen = result.channels[1].open;
    result.avx2 = Fft::avx2Available(); result.audioDevice = audioOutput_.deviceName(); result.audioError = audioOutput_.lastError()+routedAudioError_;
    result.error = lastError(); result.iqRecording = iqRecorder_.active(); result.audioRecording = audioRecorder_.active();
    result.pluginsEnabled = pluginsEnabled(); result.iqRecordingBytes = iqRecorder_.bytesWritten();
    result.audioRecordingBytes = audioRecorder_.bytesWritten();
    result.iqProgress = iqRecorder_.progress();
    result.audioProgress = audioRecorder_.progress();
    if (const auto loss=lastLoss_.load(std::memory_order_relaxed)) {
        const auto cause=unsigned(loss&0xffffu);
        result.lastLossSeconds=double(loss>>16)*1.e-6;
        result.lastLossReason=cause==mixLoss ? "mix_alignment" : cause==audioFull ? "audio_queue" :
                              cause==fftSkipped ? "fft_skip" : SampleGap{cause}.names();
    }
    const auto newer=[&](std::int64_t ns,const char* reason) {
        if (ns && ns>=start && (ns-start)*1.e-9>result.lastLossSeconds) {
            result.lastLossSeconds=double(ns-start)*1.e-9;
            result.lastLossReason=reason;
        }
    };
    newer(result.monitor.lastUnderrunNs,"audio_underrun");
    for (const auto& m:result.vfoMonitors) newer(m.lastUnderrunNs,"vfo_underrun");
    newer(result.iqProgress.lastLossNs,"iq_writer");
    newer(result.audioProgress.lastLossNs,"audio_writer");
    result.recordingError = iqRecorder_.lastError();
    if (!audioRecorder_.lastError().empty()) {
        if (!result.recordingError.empty()) result.recordingError += "\n";
        result.recordingError += audioRecorder_.lastError();
    }
    result.positionSeconds = positionSeconds(); result.durationSeconds = durationSeconds();
    return result;
}
} // namespace sdrx

