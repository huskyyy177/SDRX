#include "core/ReceiverEngine.h"
#include "dsp/AnalysisBank.h"
#include "audio/VstEffect.h"
#include "core/TuningLimits.h"
#include "dsp/LoadGuard.h"
#include "audio/MonitorGain.h"
#include "log/Metrics.h"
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
constexpr std::size_t kSourceBlock = 4096;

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
class SourceControlLock {
public:
    SourceControlLock(std::mutex& mutex, std::condition_variable& ready, std::atomic<unsigned>& pending)
        : lock_(mutex, std::defer_lock), ready_(ready), pending_(pending) {
        pending_.fetch_add(1, std::memory_order_acq_rel);
        try { lock_.lock(); }
        catch (...) {
            pending_.fetch_sub(1, std::memory_order_acq_rel);
            ready_.notify_all();
            throw;
        }
    }
    ~SourceControlLock() {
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
                               DemodParams demodParams, PluginManager* plugins)
    : source_(std::move(source)),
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
        ring_.reset(); iqCorrection_.reset(); history_.reset(); historySeconds_=0;
        iqPrefix_.clear(); audioPrefix_.clear(); iqPrefixSeconds_=audioPrefixSeconds_=0; displayGuard_=0;
        queuedDspFrames_=audioPrefixAfter_=0;
        for (const auto& c : snapshotChannels()) if (c) { c->applied = 0; c->pending.clear(); if (auto m=c->native.load()) m->discontinuity(); }
        spectrumInput_.reset();
        spectrumRate_ = 0.0;
        spectrumGapSamples_ = 0;
        spectrumInputFinished_ = false;
        spectrumWorkerFinished_ = false;
        samplesRead_.store(0); samplesDropped_.store(0); spectrumFrames_.store(0);
        mixDroppedFrames_ = 0; spectrumQueueDropped_ = 0;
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
void ReceiverEngine::setDemodParams(const DemodParams& params) {
    const auto previous = channels_[0]->demod.params();
    masterVolume_.store(std::clamp(params.volume, 0.0, 1.5), std::memory_order_release);
    channels_[0]->demod.setParams(params);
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
    if (!c || (module && !c->enabled)) return false;
    c->native.store(std::move(module));
    return true;
}
std::shared_ptr<radio::NativeChannel> ReceiverEngine::nativeChannel(int id) const {
    auto c = channel(id); return c ? c->native.load() : nullptr;
}
void ReceiverEngine::requestProbe(int id, unsigned mask, ProbeTap tap) {
    if (auto c = channel(id)) c->demod.probe().request(mask, tap);
}
ProbeReading ReceiverEngine::takeProbe(int id, ProbeTap tap) {
    if (auto c = channel(id)) return c->demod.probe().take(tap);
    return {};
}
double ReceiverEngine::audioLevelDb(int id) const {
    auto c = channel(id);
    return c && c->enabled ? c->demod.audioLevelDb() : -180.0;
}
bool ReceiverEngine::setChannelParams(int id, const DemodParams& params, double pan) {
    if (!validVfo(id) || id == 0 || !std::isfinite(pan)) return false;
    if (static_cast<unsigned>(params.mode) > static_cast<unsigned>(DemodMode::Raw)
        || !std::isfinite(params.offsetHz) || !std::isfinite(params.bandwidthHz)
        || !std::isfinite(params.volume) || !std::isfinite(params.squelchDb) || params.bandwidthHz <= 0.0) {
        setError("附加 VFO 的频偏、带宽、音量和静噪必须为有效数值"); return false;
    }
    // The source publishes its negotiated rate before the DSP worker consumes its first block.
    const double rate = source_->streamSampleRate();
    const bool sideband = params.mode == DemodMode::Usb || params.mode == DemodMode::Lsb;
    const double minimum = std::min(rate * 0.4,
        params.mode == DemodMode::Cw || params.mode == DemodMode::Raw ? 100.0 : (sideband ? 500.0 : 1500.0));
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
    const auto before = c->demod.params();
    c->demod.setParams(adjusted);
    c->weight = adjusted.volume;
    c->pan = std::clamp(pan, -1.0, 1.0);
    const std::string key = std::string("vfo_") + char('a' + id);
    if (before.mode != adjusted.mode || before.bandwidthHz != adjusted.bandwidthHz
        || before.offsetHz != adjusted.offsetHz) {
        ++c->revision;
        audioRecorder_.annotate(key + ".parameters", std::string(demodModeName(adjusted.mode)) + ",offset_hz="
            + std::to_string(adjusted.offsetHz) + ",bandwidth_hz=" + std::to_string(adjusted.bandwidthHz));
    }
    if (before.volume != adjusted.volume)
        audioRecorder_.annotate(key + ".volume", std::to_string(adjusted.volume));
    return true;
}
void ReceiverEngine::enableChannel(int id, bool enabled) {
    if (id <= 0) return;
    std::lock_guard routeLock(audioRouteMutex_);
    auto c = channel(id);
    if (!c || c->enabled.exchange(enabled) == enabled) return;
    if (!enabled && recordingRoute_ == vfoRoute(id)) audioRecorder_.stop();
    if (!enabled) c->native.store(nullptr);
    ++c->revision;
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
bool ReceiverEngine::startCaptureChannel(int id,const DemodParams& p,const std::filesystem::path& path) {
    if (id<2 || !validVfo(id) || channel(id) || !running() || !setChannelParams(id,p)) return false;
    auto c=channel(id); auto writer=std::make_shared<WavRecorder>();
    RecordingOptions opt; opt.sourceName=source_->streamInfo().name; opt.encoding=WavEncoding::Pcm16;
    opt.audioRoute=vfoName(id); opt.tunedFrequencyHz=p.tunedHz; opt.demodulation=demodModeName(p.mode);
    if (!writer->start(path,kAudioSampleRate,1,NAN,opt)) { setError(writer->lastError()); removeChannel(id); return false; }
    c->weight=0; c->capture.store(writer); enableChannel(id,true); return true;
}
void ReceiverEngine::endCaptureChannel(int id) {
    if (auto c=channel(id)) if (auto writer=c->capture.exchange(nullptr)) {
        removeChannel(id); writer->stop(); if (!writer->lastError().empty()) setError(writer->lastError());
    }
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
    auto previous = spectrumConfig_;
    previous.maxFrameRate = config.maxFrameRate;
    previous.overlapPercent = config.overlapPercent;
    spectrumConfig_ = config;
    if (previous != config) {
        spectrumInput_.reset();
        spectrumGapSamples_ = 0;
        ++spectrumRevision_;
    }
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
        SourceControlLock lock(sourceMutex_, sourceControlReady_, sourceControlsPending_);
        if (action()) return true;
        const auto detail = source_->lastError(); setError(detail.empty() ? fallbackError : detail);
    } catch (const std::exception& exception) { setError(exception.what()); }
    return false;
}
bool ReceiverEngine::setCenterFrequency(double hz) {
    std::lock_guard lock(recordingControlMutex_);
    return configureSource([&] {
        if (!source_->setCenterFrequency(hz)) return false;
        invalidateRfHistory();
        resetSpectrumInput();
        iqCorrection_.reset();
        return true;
    }, "信号源不支持该中心频率");
}
bool ReceiverEngine::setGain(double db) {
    return configureSource([&] { return source_->setGain(db); }, "信号源不支持增益设置");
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
    return configureSource([&] { return source_->setAutomaticGain(enabled); }, "信号源不支持硬件 AGC");
}
bool ReceiverEngine::setDeviceAntenna(const std::string& antenna) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再切换天线接口"); return false; }
    return configureSource([&] {
        auto* hardware = dynamic_cast<SoapySource*>(source_.get());
        if (!hardware || !hardware->setAntenna(antenna)) return false;
        invalidateRfHistory();
        iqCorrection_.reset();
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
        iqCorrection_.reset();
        return true;
    }, "当前信号源不支持硬件带宽设置");
}
bool ReceiverEngine::setDeviceGainStage(const std::string& name, double db) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再修改增益级"); return false; }
    return configureSource([&] {
        auto* hardware = dynamic_cast<SoapySource*>(source_.get());
        return hardware && hardware->setGainStage(name, db);
    }, "当前信号源不支持分级增益");
}
bool ReceiverEngine::setDeviceOption(const std::string& key, const std::string& value) {
    std::lock_guard lock(recordingControlMutex_);
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再修改设备采样选项"); return false; }
    return configureSource([&] {
        auto* hardware = dynamic_cast<SoapySource*>(source_.get());
        if (!hardware || !hardware->setDeviceOption(key, value)) return false;
        invalidateRfHistory();
        iqCorrection_.reset();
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
        iqCorrection_.reset();
        return true;
    }, "当前信号源不支持变频器频移");
}
bool ReceiverEngine::setInputCorrection(bool correctIq, bool invertSpectrum, bool removeDc) {
    std::lock_guard lock(recordingControlMutex_);
    SourceControlLock sourceLock(sourceMutex_, sourceControlReady_, sourceControlsPending_);
    if (correctIq == correctIq_ && invertSpectrum == invertSpectrum_ && removeDc == removeDc_) return true;
    if (iqRecorder_.active()) { setError("请先停止 IQ 录制，再修改 IQ 校正或反转频谱"); return false; }
    removeDc_ = removeDc; correctIq_ = correctIq; invertSpectrum_ = invertSpectrum; iqCorrection_.reset();
    invalidateRfHistory();
    resetSpectrumInput();
    audioRecorder_.annotate("source.remove_dc", removeDc ? "true" : "false");
    audioRecorder_.annotate("source.iq_correction", correctIq ? "true" : "false");
    audioRecorder_.annotate("source.invert_spectrum", invertSpectrum ? "true" : "false");
    return true;
}
std::optional<SoapySourceSettings> ReceiverEngine::deviceSettings() {
    const auto* hardware = dynamic_cast<const SoapySource*>(source_.get());
    if (hardware == nullptr) return std::nullopt;
    SourceControlLock lock(sourceMutex_, sourceControlReady_, sourceControlsPending_);
    if (!hardware->isOpen()) return std::nullopt;
    return hardware->settings();
}
void ReceiverEngine::setPreroll(unsigned seconds, AudioRoute route) {
    std::lock_guard control(recordingControlMutex_);
    SourceControlLock source(sourceMutex_,sourceControlReady_,sourceControlsPending_);
    std::lock_guard audio(audioRouteMutex_);
    if (seconds!=preSeconds_) { iqPrefix_.clear(); iqPrefixSeconds_=0; }
    if (seconds!=preSeconds_ || preRoute_!=route) { audioPrefix_.clear(); audioPrefixSeconds_=0; audioPrefixAfter_=queuedDspFrames_; }
    preRoute_=route; preSeconds_=std::min(seconds,30u);
}
bool ReceiverEngine::startIqRecording(const std::filesystem::path& path,bool includeHistory) {
    std::lock_guard recordingLock(recordingControlMutex_);
    SourceControlLock lock(sourceMutex_, sourceControlReady_, sourceControlsPending_);
    if (iqRecorder_.active()) { setError("已有 IQ 录制在进行"); return false; }
    if (!source_->ready()) { setError("信号源尚未收到数据，暂不能录制 IQ"); return false; }
    auto options = recordingOptions_;
    const auto source = source_->streamInfo();
    const auto demod = channels_[0]->demod.params();
    // The same source lock covers DSP processing and the first recorded block.
    options.iqProcessing = {correctIq_, invertSpectrum_, removeDc_};
    options.frequencyCorrectionPpm = sourcePpm_;
    options.sourceName = source.name;
    options.tunedFrequencyHz = source.centerFrequency + demod.offsetHz;
    options.demodulation = demodModeName(demod.mode);
    options.recordRfBlocks = true;
    const bool result = iqRecorder_.start(path, source.sampleRate, 2, source.centerFrequency, options,
        includeHistory ? iqPrefix_.take() : std::deque<HistoryBlock>{});
    iqPrefixSeconds_=iqPrefix_.seconds();
    if (!result) setError(iqRecorder_.lastError());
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
    if (!result) setError(audioRecorder_.lastError());
    if (result && !onSquelch && route==preRoute_) for (const auto& b:audioPrefix_.take())
        audioRecorder_.pushStereo(reinterpret_cast<const float*>(b.bytes.data()),b.bytes.size()/sizeof(float));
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
    SourceControlLock lock(sourceMutex_, sourceControlReady_, sourceControlsPending_);
    history_.enable(enabled); historySeconds_=0;
}
double ReceiverEngine::historySeconds() { return historySeconds_.load(); }
IqHistory::Snapshot ReceiverEngine::snapshotHistory() {
    SourceControlLock lock(sourceMutex_, sourceControlReady_, sourceControlsPending_);
    return history_.snapshot();
}
void ReceiverEngine::sourceLoop(std::stop_token stop) {
    try {
        // Keep file pacing/control latency near 20 ms even for low-rate IQ WAVs.
        const auto blockSize = std::clamp<std::size_t>(
            static_cast<std::size_t>(std::llround(source_->info().sampleRate * 0.020)), 16, kSourceBlock);
        std::vector<cf32> block(blockSize);
        std::uint64_t lastDrops=source_->droppedSamples();
        while (!stop.stop_requested() && running()) {
            std::ptrdiff_t count;
            {
                std::unique_lock lock(sourceMutex_);
                sourceControlReady_.wait(lock, [&] {
                    return sourceControlsPending_.load(std::memory_order_acquire) == 0
                        || stop.stop_requested() || !running();
                });
                if (stop.stop_requested() || !running()) break;
                count = source_->read(block.data(), block.size());
                if (count > static_cast<std::ptrdiff_t>(block.size()))
                    throw std::runtime_error("Source returned more samples than requested");
                if (count > 0 && !stop.stop_requested() && running()) {
                    const auto size = static_cast<std::size_t>(count);
                    const auto rate = source_->streamSampleRate();
                    iqCorrection_.process(block.data(), size, rate, correctIq_, invertSpectrum_, removeDc_);
                    const double center = source_->lastReadCenterFrequency();
                    if (const auto seconds=preSeconds_.load(std::memory_order_relaxed)) {
                        const auto drops=source_->droppedSamples();
                        if (drops!=lastDrops) invalidateRfHistory();
                        lastDrops=drops;
                        iqPrefix_.append(block.data(),size,rate,seconds,RfBlockState{center,sourcePpm_,source_->lastReadTimeNs()});
                        iqPrefixSeconds_=iqPrefix_.seconds();
                    }
                    if (history_.enabled()) { history_.push(std::span(block).first(size),rate,center); historySeconds_=history_.seconds(); }
                    if (feeds_ && feeds_->sharedIq) feeds_->sharedIq->publish(block.data(), size, rate, center);
                    if (feeds_) feeds_->iq.publish(block.data(), size, rate, center);
                    feedSpectrum(block.data(), size, rate, center);
                }
                // Read and enqueue are one operation relative to startIqRecording.
                // A control waiting for this read starts recording at the next block,
                // never at a block that was already acquired before it took effect.
                if (count > 0 && !stop.stop_requested() && running() && iqRecorder_.active()) {
                    iqRecorder_.pushIq(block.data(), static_cast<std::size_t>(count),
                        {source_->lastReadCenterFrequency(), sourcePpm_, source_->lastReadTimeNs()});
                }
                if (count>0 && !stop.stop_requested() && running()) {
                    const auto size=static_cast<std::size_t>(count);
                    samplesRead_.fetch_add(size,std::memory_order_relaxed);
                    const auto written=ring_.write(block.data(),size);
                    queuedDspFrames_+=written;
                    if (written<size) {
                        samplesDropped_.fetch_add(size-written,std::memory_order_relaxed);
                        std::lock_guard audio(audioRouteMutex_);
                        audioPrefix_.clear(); audioPrefixSeconds_=0; audioPrefixAfter_=queuedDspFrames_;
                    }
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
void ReceiverEngine::invalidateRfHistory() {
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
    spectrumGapSamples_ = 0;
    ++spectrumRevision_;
}

void ReceiverEngine::feedSpectrum(const cf32* samples, std::size_t count, double rate, double center) {
    {
        const std::lock_guard lock(spectrumMutex_);
        if (spectrumRate_ != rate || spectrumCenter_ != center) {
            spectrumRate_ = rate;
            spectrumCenter_ = center;
            spectrumGapSamples_ = 0;
            spectrumInput_.reset();
            ++spectrumRevision_;
        }
        if (spectrumInput_.writeAvailable() < count) {
            const auto dropped = spectrumInput_.readAvailable();
            spectrumGapSamples_ += dropped;
            spectrumQueueDropped_.fetch_add(dropped, std::memory_order_relaxed);
            spectrumInput_.reset();
        }
        spectrumInput_.write(samples, count);
    }
    spectrumWake_.notify_one();
}

void ReceiverEngine::spectrumLoop(std::stop_token stop) {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    try {
        WorkerLoadWindow load;
        std::optional<SpectrumEngine> spectrum;
        std::uint64_t previousRevision = 0;
        std::vector<cf32> block(kSourceBlock);
        while (!stop.stop_requested()) {
            SpectrumConfig config;
            std::uint64_t revision;
            double rate, center;
            std::size_t count;
            std::uint64_t gapSamples;
            std::size_t backlog;
            std::chrono::steady_clock::time_point began;
            {
                std::unique_lock lock(spectrumMutex_);
                if (!spectrumWake_.wait(lock, stop, [&] {
                        return spectrumInput_.readAvailable() > 0 || spectrumInputFinished_;
                    })) break;
                began = std::chrono::steady_clock::now();
                count = spectrumInput_.read(block.data(), block.size());
                if (!count) break;
                rate = spectrumRate_;
                center = spectrumCenter_;
                config = spectrumConfig_;
                revision = spectrumRevision_;
                gapSamples = std::exchange(spectrumGapSamples_, 0);
                backlog = spectrumInput_.readAvailable();
            }
            auto previous = spectrum ? spectrum->config() : config;
            LoadGuard guard; guard.level=displayGuard_.load(std::memory_order_relaxed);
            config.maxFrameRate=guard.fps(config.maxFrameRate);
            if (guard.level) config.overlapPercent=0;
            previous.maxFrameRate = config.maxFrameRate;
            previous.overlapPercent = config.overlapPercent;
            if (!spectrum || spectrum->sampleRate() != rate || previous != config) {
                spectrum.reset();
                spectrum.emplace(rate, config);
            } else if (previousRevision != revision) {
                spectrum->restart();
            }
            if (gapSamples != 0) spectrum->discardPartial(gapSamples);
            if (spectrum->config().maxFrameRate != config.maxFrameRate || spectrum->config().overlapPercent != config.overlapPercent)
                spectrum->setCadence(config.maxFrameRate, config.overlapPercent);
            previousRevision = revision;
            // Only skip when enough newer samples are queued for another due frame.
            if (backlog >= 4 * block.size() && static_cast<double>(backlog) >= spectrum->hopSamples()) {
                // Keep the full IQ window, but spend CPU on FFTs near the live
                // edge when the input can arrive faster than we can analyze it.
                spectrum->process(block.data(), count, {});
            } else {
                spectrum->processOwned(block.data(), count, [&](SpectrumFrameLease frame) {
                    if (stop.stop_requested()) return;
                    {
                        std::lock_guard lock(spectrumMutex_);
                        if (revision != spectrumRevision_) return;
                    }
                    frame->centerFrequency = center;
                    spectrumFrames_.fetch_add(1, std::memory_order_relaxed);
                    FrameCallback callback;
                    { std::lock_guard lock(callbackMutex_); callback = frameCallback_; }
                    if (callback) callback(std::move(frame));
                });
            }
            gpuFft_.store(spectrum->usingGpu(), std::memory_order_relaxed);
            if (load.record(began, fftLoad_) > 0.0)
                metricSet("fft.load_percent", fftLoad_.load(std::memory_order_relaxed));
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
#ifdef _WIN32
    AudioWorkerPriority priority(audioEnabled_);
#endif
    try {
        std::vector<cf32> block(kSourceBlock);
        std::vector<float> audio, mono, side;
        const auto& kernels = detail::streamKernels();
        WorkerLoadWindow load;
        std::uint64_t previousFrames = 0;
        bool previousPluginsEnabled = false, decodersWereEnabled = false;
        std::array<ProbeFormat, kMaxVfos> decoderFormats{};
        std::array<std::string,kMaxVfos> previousPluginMode;
        std::array<std::shared_ptr<Channel>, kMaxVfos> previous{};
        std::unique_ptr<AnalysisBank> sharedBank;
        std::array<std::vector<cf32>, AnalysisBank::bins> subbands;
        std::array<int,kMaxVfos> previousBin;
        previousBin.fill(-1);
        double bankRate = 0, bankCenter = 0;
        MonitorGain monitorLeft(kAudioSampleRate), monitorRight(kAudioSampleRate);
        LoadGuard guard;
        std::uint64_t previousLoss=0;
        bool congested=false;
        std::array<ProbeFormat,kMaxVfos> audioFormats{};
        std::uint64_t consumed=0;
        while (!stop.stop_requested()) {
            const auto count = ring_.read(block.data(), block.size());
            if (count == 0) {
                if (sourceFinished_.load(std::memory_order_acquire)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue;
            }
            const auto began = std::chrono::steady_clock::now();
            const double rate = source_->streamSampleRate();
            const bool decode = plugins_ && pluginsEnabled();
            const auto blockStart=consumed; consumed+=count;
            auto live = snapshotChannels();
            std::array<DemodParams,kMaxVfos> requests;
            std::array<int,kMaxVfos> bin;
            bin.fill(-1);
            std::array<bool,AnalysisBank::bins> used{};
            int eligible = 0;
            for (int id = 0; id < kMaxVfos; ++id) {
                if (!live[id] || !live[id]->enabled) { live[id].reset(); continue; }
                auto& p = requests[id] = live[id]->demod.params();
                if (p.mode != DemodMode::Am && p.mode != DemodMode::Nfm && p.mode != DemodMode::Cw && p.mode != DemodMode::Dsb) continue;
                if (p.noiseBlanker || p.snrSquelch) continue;
                bin[id] = AnalysisBank::channelBin(p.offsetHz, p.bandwidthHz, rate);
                if (bin[id] >= 0) { ++eligible; used[bin[id]] = true; }
            }
            const double center = requests[0].tunedHz - requests[0].offsetHz;
            if (eligible >= 4) {
                if (!sharedBank || bankRate != rate || bankCenter != center) {
                    sharedBank = std::make_unique<AnalysisBank>(); bankRate = rate; bankCenter = center;
                    previousBin.fill(-1);
                }
                for (auto& samples : subbands) samples.clear();
                sharedBank->process(std::span(block).first(count), [&](const auto& group) {
                    for (int b = 0; b < AnalysisBank::bins; ++b) if (used[b]) subbands[b].push_back(group[b]);
                });
            } else { bin.fill(-1); sharedBank.reset(); }
            bankChannels_.store(sharedBank ? eligible : 0, std::memory_order_relaxed);
            bool resetMix = false, raw = false, builtinAgc = false;
            for (int id = 0; id < kMaxVfos; ++id) {
                auto& c = live[id];
                if (c != previous[id]) resetMix = true;
                if (!c) {
                    if (plugins_ && previous[id]) plugins_->resetChannel(id);
                    continue;
                }
                const auto revision = c->revision.load();
                const double inputRate = bin[id] >= 0 ? rate / AnalysisBank::bins : rate;
                if (revision != c->applied || c->demod.sourceRate() != inputRate || previousBin[id] != bin[id]) {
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
                    const int signedBin = bin[id] < AnalysisBank::bins / 2 ? bin[id] : bin[id] - AnalysisBank::bins;
                    request.offsetHz -= signedBin * inputRate;
                    const auto& subband = subbands[bin[id]];
                    c->demod.processStereo(subband.data(), subband.size(), c->bus, request);
                } else c->demod.processStereo(block.data(), count, c->bus, request);
                bool decodedAudio = false;
                if (auto module = c->native.load()) {
                    const auto& p = c->demod.processedParams();
                    const double shift = p.mode == DemodMode::Usb ? p.bandwidthHz*.5 : p.mode == DemodMode::Lsb ? -p.bandwidthHz*.5 : 0;
                    module->feed(c->demod.processedIf(), c->demod.channelRate(), p.tunedHz+shift, p.bandwidthHz);
                    decodedAudio = module->renderSpeech(c->bus);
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
                builtinAgc |= c->demod.processedAgc();
            }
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
            for (int id = 0; id < kMaxVfos; ++id) if (const auto& c = live[id]) {
                const float weight = static_cast<float>(c->weight.load());
                const float pan = static_cast<float>(c->pan.load());
                const float left = weight * (1.0f - std::max(0.0f, pan));
                const float right = weight * (1.0f + std::min(0.0f, pan));
                totalWeight += weight;
                if (auto lost = c->pending.mix(c->bus, audio, left, right))
                    mixDroppedFrames_.fetch_add(lost, std::memory_order_relaxed);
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
            // Every output bus shares the same finite-value and level limits.
            const auto clean = [&kernels](std::vector<float>& bus) {
                kernels.monitor(bus.data(), bus.size(), 1, 0, 0);
            };
            clean(audio);
            const auto monitorRoute = monitorRoute_.load(std::memory_order_acquire);
            for (const auto& c : live) if (c) clean(c->bus);
            for (const auto& c:live) if (c) if (auto writer=c->capture.load()) writer->pushStereo(c->bus.data(),c->bus.size());
            for (int id=0;id<kMaxVfos;++id) if (live[id] && vfoOutputEnabled_[id].load(std::memory_order_relaxed)) {
                const auto& bus=live[id]->bus;
                side.assign(bus.begin(),bus.end());
                const auto gain=float(masterVolume_.load(std::memory_order_relaxed));
                for (auto& v:side) v=std::clamp(v*gain,-1.f,1.f);
                auto written=vfoOutputs_[id]->push(side.data(),side.size());
                audioDropped_.fetch_add((side.size()-written)/2,std::memory_order_relaxed);
            }
            if (audioRecorder_.active() || preSeconds_.load(std::memory_order_relaxed)) {
                std::lock_guard routeLock(audioRouteMutex_);
                bool changed=resetMix;
                for (int id=0;id<kMaxVfos;++id) if (live[id]) {
                    const auto& p=live[id]->demod.processedParams();
                    const ProbeFormat fmt{rate,p.tunedHz,p.bandwidthHz,p.offsetHz,static_cast<int>(p.mode)};
                    if (fmt!=audioFormats[id] && (preRoute_==AudioRoute::Mix || int(preRoute_)==id)) changed=true;
                    audioFormats[id]=fmt;
                }
                if (changed) audioPrefix_.clear();
                const auto* bus=preRoute_==AudioRoute::Mix ? &audio : live[int(preRoute_)] ? &live[int(preRoute_)]->bus : nullptr;
                if (bus && blockStart>=audioPrefixAfter_) audioPrefix_.append(bus->data(),bus->size()/2,kAudioSampleRate,preSeconds_.load());
                audioPrefixSeconds_=audioPrefix_.seconds();
                if (!audioRecorder_.active()) {} else if (recordingRoute_ == AudioRoute::Mix) audioRecorder_.pushStereo(audio.data(), audio.size());
                else if (const auto& c = live[static_cast<int>(recordingRoute_)]; c && c == channel(static_cast<int>(recordingRoute_)) && c->enabled) {
                    audioRecorder_.pushGatedStereo(c->bus.data(), c->bus.size(), c->demod.squelchOpen());
                }
            }
            if (!audio.empty() || monitorRoute != AudioRoute::Mix) {
                if (monitorRoute != AudioRoute::Mix) {
                    const int id = static_cast<int>(monitorRoute);
                    if (validVfo(id) && live[id]) audio.swap(live[id]->bus);
                    else std::fill(audio.begin(), audio.end(), 0.0f);
                }
                if (feeds_) feeds_->audio.publish(audio.data(), audio.size()/2, kAudioSampleRate, 0);
                // Listening gain follows every processor, so AGC cannot undo the slider.
                const auto gain = static_cast<float>(masterVolume_.load(std::memory_order_acquire));
                const auto pan = static_cast<float>(monitorBalance_.load(std::memory_order_relaxed));
                monitorLeft.setTarget(gain * (1.0f - std::max(0.0f, pan)));
                monitorRight.setTarget(gain * (1.0f + std::min(0.0f, pan)));
                const auto frames = audio.size()/2;
                mono.resize(frames); side.resize(frames);
                kernels.split(audio.data(), mono.data(), side.data(), frames);
                monitorLeft.process(mono.data(), frames);
                monitorRight.process(side.data(), frames);
                kernels.pack(mono.data(), side.data(), audio.data(), frames);
                if (audioEnabled_ && audioOutput_.running()) {
                    const auto written = audioOutput_.push(audio.data(), audio.size());
                    if (written < audio.size()) audioDropped_.fetch_add((audio.size() - written) / 2, std::memory_order_relaxed);
                }
            }
            congested |= ring_.readAvailable() >= (1u<<17);
            if (const double elapsed = load.record(began, dspLoad_); elapsed > 0.0) {
                const auto loss=samplesDropped_.load()+audioDropped_.load()+source_->droppedSamples()
                    +spectrumQueueDropped_.load()+mixDroppedFrames_.load()+audioOutput_.underruns();
                guard.observe(congested || loss!=previousLoss || dspLoad_.load()>87 || fftLoad_.load()>90);
                previousLoss=loss; congested=false; displayGuard_=guard.level;
                const auto frames = spectrumFrames_.load(std::memory_order_relaxed);
                fftFps_.store(static_cast<double>(frames - previousFrames) / elapsed, std::memory_order_relaxed);
                previousFrames = frames;
                metricSet("dsp.load_percent", dspLoad_.load(std::memory_order_relaxed));
                metricSet("fft.fps", fftFps_.load(std::memory_order_relaxed));
                metricSet("source.samples_read", static_cast<double>(samplesRead_.load(std::memory_order_relaxed)));
                metricSet("source.samples_dropped", static_cast<double>(samplesDropped_.load(std::memory_order_relaxed) + source_->droppedSamples()));
                metricSet("audio.underruns", static_cast<double>(audioOutput_.underruns()));
                metricSet("audio.buffer_ms", audioOutput_.bufferFillMs());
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
    running_.store(false, std::memory_order_release);
    source_->requestStop();
    sourceControlReady_.notify_all();
    audioOutput_.stop();
    for (auto& endpoint:vfoOutputs_) if (endpoint) endpoint->stop();
    // On natural EOF/error, finalize recordings without joining from a worker.
    // Explicit Stop/Seek leaves this to stopStreams(), which knows whether to preserve them.
    if (!stop.stop_requested()) { iqRecorder_.finish(); audioRecorder_.finish(); }
    for (auto& c : snapshotChannels()) if (c) if (auto module = c->native.load()) {
        if (module->kind == radio::RxKind::File) module->discontinuity();
    }
}
EngineStats ReceiverEngine::stats() const {
    EngineStats result;
    result.bankChannels = bankChannels_.load(std::memory_order_relaxed);
    result.gpuFft = gpuFft_.load(std::memory_order_relaxed);
    result.displayGuard=displayGuard_; result.iqPrerollSeconds=iqPrefixSeconds_; result.audioPrerollSeconds=audioPrefixSeconds_;
    result.running = running(); result.audioRunning = audioOutput_.running();
    result.sourceReady = result.running && source_->ready();
    result.source = source_->streamInfo();
    result.samplesRead = samplesRead_.load(std::memory_order_relaxed);
    result.samplesDropped = samplesDropped_.load(std::memory_order_relaxed) + source_->droppedSamples();
    result.spectrumFrames = spectrumFrames_.load(std::memory_order_relaxed);
    result.audioDropped = audioDropped_.load(std::memory_order_relaxed);
    result.mixDroppedFrames = mixDroppedFrames_.load(std::memory_order_relaxed);
    result.spectrumQueueDropped = spectrumQueueDropped_.load(std::memory_order_relaxed);
    result.audioUnderruns = audioOutput_.underruns();
    result.dspLoadPercent = result.running ? dspLoad_.load(std::memory_order_relaxed) : 0.0;
    result.fftLoadPercent = result.running ? fftLoad_.load(std::memory_order_relaxed) : 0.0;
    result.fftFps = result.running ? fftFps_.load(std::memory_order_relaxed) : 0.0;
    result.ringFillPercent = std::min(100.0, static_cast<double>(ring_.readAvailable()) / ring_.capacity() * 100.0);
    result.audioBufferMs = audioOutput_.bufferFillMs();
    result.channelPowerDb = channels_[0]->demod.channelPowerDb(); result.squelchOpen = channels_[0]->demod.squelchOpen();
    result.stereoLocked = channels_[0]->demod.stereoLocked(); result.stereoBlend = channels_[0]->demod.stereoBlend();
    const auto live = snapshotChannels();
    for (int id = 0; id < kMaxVfos; ++id) if (const auto& c = live[id]; c && c->enabled) {
        result.channels[id] = {true, c->demod.squelchOpen(), c->demod.referencePowerDb(), c->demod.channelPowerDb(), c->demod.squelchSnrDb(), c->demod.classification()};
    }
    result.audioGateOpen = audioRecorder_.gateOpen();
    result.secondaryEnabled = result.channels[1].receiving;
    result.secondaryPowerDb = result.channels[1].powerDb;
    result.secondarySquelchOpen = result.channels[1].open;
    result.rds = channels_[0]->demod.rdsStatus(); result.classification = channels_[0]->demod.classification();
    result.avx2 = Fft::avx2Available(); result.audioDevice = audioOutput_.deviceName(); result.audioError = audioOutput_.lastError()+routedAudioError_;
    result.error = lastError(); result.iqRecording = iqRecorder_.active(); result.audioRecording = audioRecorder_.active();
    result.pluginsEnabled = pluginsEnabled(); result.iqRecordingBytes = iqRecorder_.bytesWritten();
    result.audioRecordingBytes = audioRecorder_.bytesWritten();
    result.iqProgress = iqRecorder_.progress();
    result.audioProgress = audioRecorder_.progress();
    result.recordingError = iqRecorder_.lastError();
    if (!audioRecorder_.lastError().empty()) {
        if (!result.recordingError.empty()) result.recordingError += "\n";
        result.recordingError += audioRecorder_.lastError();
    }
    result.positionSeconds = positionSeconds(); result.durationSeconds = durationSeconds();
    return result;
}
} // namespace sdrx

