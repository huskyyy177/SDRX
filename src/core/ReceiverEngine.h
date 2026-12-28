#pragma once

#include "audio/AudioOutput.h"
#include "audio/MixCarry.h"
#include "core/SampleSource.h"
#include "core/IqHistory.h"
#include "core/SampleBroadcast.h"
#include "core/SoapySource.h"
#include "core/IqBlockPool.h"
#include "core/WavRecorder.h"
#include "core/Vfo.h"
#include "radio/NativeChannel.h"
#include <array>
#include <deque>
#include "dsp/Demodulator.h"
#include "dsp/IqCorrection.h"
#include "dsp/SpectrumEngine.h"
#include "plugin/PluginManager.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace sdrx {

namespace audio { class AudioStream; }
class VstEffect;
class BurstCapture;
class IqTrigger;
class CoherentCapture;

struct VfoStats {
    bool receiving = false, open = false;
    double referenceDb = -200.0;
    double powerDb = -200.0, snrDb = std::numeric_limits<double>::quiet_NaN();
    SignalEstimate classification;
};
struct EngineStats {
    std::uint64_t receiverId=0;
    double elapsedSeconds=0, dspHeadroomMs=0, spectrumHeadroomMs=0;
    double lastLossSeconds=-1, lastBlockAgeMs=-1;
    std::int64_t lastBlockUtcMs=0; // Host receipt time, distinct from capture UTC.
    std::string lastLossReason;
    LatencyStats fftPublication, presentation;
    FrameCadence spectrumCadence;
    FftResources fftResources;
    unsigned fftWorkers=0;
    std::size_t idleSpectrumBytes=0;
    std::array<VfoStats, kMaxVfos> channels{};
    bool calibrationHold=false,adcOverload=false;
    bool audioGateOpen = false;
    bool running = false;
    bool sourceReady = false;
    bool audioRunning = false;
    SourceInfo source;
    std::uint64_t samplesRead = 0;
    std::uint64_t samplesDropped = 0;
    std::uint64_t sourceOverflows = 0;
    double sourceControlPeakMs=0,sourceReadWaitPeakMs=0;
    InputLoss inputLoss;
    TuneStatus tuning;
    std::uint64_t rfRevision=0, dspResets=0, staleIq=0, iqGapCount=0;
    std::uint64_t spectrumFrames = 0;
    std::uint64_t skippedFftWindows = 0;
    std::uint64_t audioDropped = 0;
    std::uint64_t mixDroppedFrames = 0, spectrumQueueDropped = 0;
    std::uint64_t audioUnderruns = 0;
    MonitorStats monitor;
    std::array<MonitorStats,kMaxVfos> vfoMonitors{};
    double dspLoadPercent = 0.0;
    double fftLoadPercent = 0.0;
    double fftFps = 0.0;
    int bankChannels = 0, bankBins = 0, bankOversampling = 0;
    bool gpuFft = false;
    int displayGuard = 0;
    double iqPrerollSeconds = 0, audioPrerollSeconds = 0;
    double ringFillPercent = 0.0;
    double audioBufferMs = 0.0;
    double channelPowerDb = -200.0;
    bool squelchOpen = false;
    bool stereoLocked = false;
    double stereoBlend = 0.0;
    bool secondaryEnabled = false;
    double secondaryPowerDb = -200.0;
    bool secondarySquelchOpen = false;
    RdsSnapshot rds;
    SignalEstimate classification;
    bool avx2 = false;
    std::string audioDevice;
    std::string audioError;
    std::string error;
    bool iqRecording = false;
    bool audioRecording = false;
    bool pluginsEnabled = false;
    std::uint64_t iqRecordingBytes = 0;
    std::uint64_t audioRecordingBytes = 0;
    RecordingProgress iqProgress, audioProgress;
    std::string recordingError;
    double positionSeconds = 0.0;
    double durationSeconds = 0.0;
};

class ReceiverEngine {
public:
    using FrameCallback = std::function<void(SpectrumFrameLease)>;
    ReceiverEngine(std::unique_ptr<ISampleSource> source, SpectrumConfig spectrumConfig,
                   DemodParams demodParams, PluginManager* plugins, std::uint64_t receiverId=newReceiverId());
    ~ReceiverEngine();
    ReceiverEngine(const ReceiverEngine&) = delete;
    ReceiverEngine& operator=(const ReceiverEngine&) = delete;

    bool start(bool enableAudio = true);
    void setAudioEffect(std::shared_ptr<VstEffect> effect, int vfo = -1);
    void stop();
    bool running() const { return running_.load(std::memory_order_acquire); }
    bool setNativeChannel(int id, std::shared_ptr<radio::NativeChannel> module);
    std::shared_ptr<radio::NativeChannel> nativeChannel(int id) const;
    void setBroadcast(std::shared_ptr<ReceiverBroadcast> feeds) { feeds_ = std::move(feeds); } // stopped engine only
    // Both endpoints are attached while stopped. Their subscriptions can then
    // start, change or stop independently of the DSP and playback threads.
    void setAudioAnalysis(std::shared_ptr<audio::AudioStream> port,
                          std::shared_ptr<audio::AudioStream> capture = {}) {
        analysis_ = std::move(port);
        capture_ = std::move(capture);
    }
    void setFrameCallback(FrameCallback callback);
    void requestProbe(int id, unsigned mask, ProbeTap integrate = ProbeTap::Off, ZoomSettings zoom = {});
    ProbeReading takeProbe(int id, ProbeTap tap);
    void setPrimaryMix(double weight, double pan) { channels_[0]->weight = weight; channels_[0]->pan = pan; }
    void setDemodParams(const DemodParams& params);
    bool setChannelParams(int id, const DemodParams& params, double pan = 0.0);
    bool setDualCapture(std::shared_ptr<CoherentCapture> capture);
    void setIqTrigger(std::shared_ptr<IqTrigger> capture);
    void setBurstCapture(std::shared_ptr<BurstCapture> capture);
    void enableChannel(int id, bool enabled, bool retainModule=false);
    void removeChannel(int id);
    bool setSecondaryDemodParams(const DemodParams& p) { return setChannelParams(1, p); }
    void setSecondaryEnabled(bool enabled) { enableChannel(1, enabled); }
    bool secondaryEnabled() const { return channels_[1]->enabled.load(); }
    DemodParams secondaryDemodParams() const { return channels_[1]->demod.params(); }
    void setSpectrumConfig(const SpectrumConfig& config);
    std::uint64_t rfRevision() const { return rfRevision_.load(); }
    Demodulator::ScanReading scanReading() const {
        return appliedRf_.load()==rfRevision() && channels_[0]->current()
            ? channels_[0]->demod.scanReading() : Demodulator::ScanReading{};
    }
    DemodParams demodParams() const { return channels_[0]->demod.params(); }
    const ISampleSource& source() const { return *source_; }
    SourceInfo sourceInfo() const { return source_->streamInfo(); }
    EngineStats stats() const;
    bool beginPowerWindow(int id);
    void cancelPowerWindow(int id);
    PowerSample powerSample(int id) const;
    std::string lastError() const;

    bool setPlaybackLoop(bool enabled);
    bool seek(double seconds);
    auto recordedAt(double seconds) const { return source_->recordedAt(seconds); }
    double positionSeconds() const { return source_->positionSeconds(); }
    double durationSeconds() const { return source_->durationSeconds(); }
    bool setCenterFrequency(double hz, const SoapyRetune& request={},
                            const std::function<void(double)>& commit={});
    bool setGain(double db);
    bool setNextPps(std::int64_t ns);
    bool setFrequencyCorrection(double ppm);
    bool setAutomaticGain(bool enabled);
    bool setDeviceAntenna(const std::string& antenna);
    bool setDeviceBandwidth(double hz);
    bool setDeviceGainStage(const std::string& name, double db);
    bool setDeviceOption(const std::string& key, const std::string& value);
    bool setFrequencyShift(double hz);
    bool setInputCorrection(bool correctIq, bool invertSpectrum, bool removeDc = false);
    // Device readback copied between source reads; empty for nonhardware sources.
    std::optional<SoapySourceSettings> deviceSettings();
    void setPluginsEnabled(bool enabled) { pluginsEnabled_.store(enabled, std::memory_order_release); }
    bool pluginsEnabled() const { return pluginsEnabled_.load(std::memory_order_acquire); }
    auto takeIqWindows() {return iqRecorder_.takeWindows();}
    std::uint64_t iqSession() const {return iqSession_.load();}
    std::uint64_t audioSession() const {return audioSession_.load();}
    bool startIqRecording(const std::filesystem::path& path, bool includeHistory=true,
                          std::optional<int> missionVfo={},std::uint64_t* historyStart=nullptr);
    void setPreroll(unsigned seconds, AudioRoute route);
    bool startAudioRecording(const std::filesystem::path& path, AudioRoute route = AudioRoute::Mix,
                             unsigned channels = 2, WavEncoding encoding = WavEncoding::Float32, bool onSquelch = false);
    void setVfoOutput(int id,const std::string& device) {
        vfoOutputIds_[id]=device; // UI thread, consumed at next start after all workers join.
        if (device.empty()) vfoOutputEnabled_[id].store(false);
    }
    void setAudioDevice(const std::string& id) { audioOutput_.selectDevice(id); }
    void setMonitorRoute(AudioRoute route) { monitorRoute_.store(route); }
    void setAudioLatency(int ms);
    void setMonitorBalance(double balance) { monitorBalance_.store(balance, std::memory_order_relaxed); }
    double audioLevelDb(int id) const;
    void setRecordingOptions(std::uint64_t segmentBytes, bool writeMetadata, WavEncoding iqEncoding = WavEncoding::Float32);
    void stopIqRecording();
    void stopAudioRecording();
    void enableHistory(bool enabled);
    void enableSurvey(bool enabled);
    double historySeconds();
    IqHistory::Frozen freezeHistory(std::size_t limit=4*1024*1024,std::uint64_t after=0);
    IqHistory::Snapshot snapshotHistory() {return freezeHistory().copy();}

private:
    void sourceLoop(std::stop_token stop);
    void dspLoop(std::stop_token stop);
    void spectrumLoop(std::stop_token stop);
    double measuredFftFps() const;
    friend struct ReceiverTestAccess;
    void feedSpectrum(const IqBlockPool::Block& samples, double rate, const RfBlockState& rf,std::int64_t inputNs);
    void resetSpectrumInput();
    void invalidateRfHistory(Gap cause=Gap::Reconfigure); // caller holds sourceMutex_
    void resetRfConsumers(); // producer-side queues, never reset the live SPSC read head
    void stopStreams(bool closeRecordings);
    void setError(std::string message);
    bool configureSource(const std::function<bool()>& action, const char* fallbackError);

    const std::uint64_t receiverId_;
    std::atomic<std::int64_t> startedNs_{0},stoppedNs_{0},lastBlockNs_{0},lastBlockUtcMs_{0};
    std::shared_ptr<SpectrumTiming> timing_;
    std::atomic_uint fftWorkers_{0};
    std::atomic<std::uint64_t> lastLoss_{0};
    static constexpr unsigned audioFull=8192,mixLoss=16384,fftSkipped=32768;
    void noteLoss(unsigned reason);
    std::unique_ptr<ISampleSource> source_;
    std::shared_ptr<ReceiverBroadcast> feeds_;
    std::shared_ptr<audio::AudioStream> analysis_, capture_;
    IqCorrection iqCorrection_;
    IqHistory history_;
    bool replayHistory_=false, surveyHistory_=false; // dispatchMutex_
    std::shared_ptr<BurstCapture> burstCapture_;
    std::shared_ptr<IqTrigger> iqTrigger_;
    Preroll iqPrefix_, audioPrefix_;
    std::uint64_t queuedDspFrames_=0, audioPrefixAfter_=0; // dispatch / audio route lock respectively
    std::atomic_uint preSeconds_{0};
    AudioRoute preRoute_=AudioRoute::Mix;
    std::atomic<double> iqPrefixSeconds_{0}, audioPrefixSeconds_{0};
    std::atomic_int bankChannels_{0}, bankBins_{0}, bankOversampling_{0};
    std::atomic_bool gpuFft_{false},calibrationHold_{false},adcOverload_{false};
    std::atomic_int displayGuard_{0};
    std::atomic<double> historySeconds_{0};
    bool correctIq_ = false, invertSpectrum_ = false, removeDc_ = false; // Protected by sourceMutex_.
    struct Channel {
        Channel(double rate, const DemodParams& p) : demod(rate, p), weight(p.volume) {}
        Demodulator demod;
        std::atomic<std::shared_ptr<radio::NativeChannel>> native;
        std::atomic<bool> enabled{false};
        std::atomic<double> weight, pan{0.0};
        // A VFO change invalidates only this channel in already acquired blocks.
        // Pair its parameters with the minimum admissible source version.
        std::mutex control;
        std::uint64_t acceptFrom=0, moduleFrom=0;
        // In-flight reads retain the offset in effect when each read began.
        struct DopplerStep { std::uint64_t version; double priorOffset; };
        std::deque<DopplerStep> dopplerSteps;
        // Audio processing edits split measurement windows without resetting RF.
        unsigned audioRevision = 0; // Protected by control
        std::atomic<unsigned> revision{1}, published{0};
        bool current() const { return enabled && published.load()==revision.load(); }
        // These buffers and the applied revision belong exclusively to the DSP worker.
        unsigned applied = 0;
        std::vector<float> bus;
        MixCarry pending;
    };
    void publishTuning(Channel& channel,const DemodParams& before,const DemodParams& after);
    using Channels = std::array<std::shared_ptr<Channel>, kMaxVfos>;
    Channels channels_; // A and the legacy B slot live for the engine's lifetime.
    mutable std::mutex channelsMutex_;
    Channels snapshotChannels() const;
    std::shared_ptr<Channel> channel(int id) const;
    AudioOutput audioOutput_;
    std::array<std::string,kMaxVfos> vfoOutputIds_;
    std::array<std::atomic_bool,kMaxVfos> vfoOutputEnabled_{};
    std::array<std::unique_ptr<AudioOutput>,kMaxVfos> vfoOutputs_;
    std::string routedAudioError_;
    PluginManager* plugins_ = nullptr;
    bool audioEnabled_ = true;
    int audioLatencyMs_ = 80;
    std::atomic<double> monitorBalance_{0.0};
    std::atomic<bool> running_{false};
    std::atomic<bool> sourceFinished_{true};
    std::atomic<bool> pluginsEnabled_{false};
    std::atomic<double> masterVolume_{0.7};
    struct DspBlock {
        RfBlockState rf;
        double rate;
        std::uint64_t version, first;
        bool clipped=false;
        std::int64_t inputNs=0;
    };
    // Keep the two existing sample budgets. Each consumer can also pin
    // one partially consumed page and one current read outside its quota.
    // Declare the pool first so it outlives the two queues and workers.
    static constexpr std::size_t dspPages=24, spectrumPages=88;
    IqBlockPool iqBlocks_{dspPages+spectrumPages+6};
    IqBlockQueue<DspBlock> blocks_{std::size_t{1} << 18,2048,dspPages};
    SampleGap pendingRfGap_;
    std::atomic<std::uint64_t> rfRevision_{0}, dspVersion_{0}, rfBarrier_{0}, appliedRf_{0};
    std::atomic<std::uint64_t> staleIq_{0}, dspResets_{0}, iqGaps_{0};
    std::jthread sourceThread_;
    std::jthread spectrumThread_;
    std::jthread dspThread_;
    // Lock order: device -> dispatch -> audio route. A complete descriptor
    // fences every read before releasing device control for the next retune.
    mutable std::mutex sourceMutex_;
    std::mutex dispatchMutex_;
    std::atomic<std::int64_t> controlPeakNs_{0},readWaitPeakNs_{0};
    std::condition_variable sourceControlReady_;
    std::atomic<unsigned> sourceControlsPending_{0};
    std::mutex callbackMutex_;
    FrameCallback frameCallback_;
    std::mutex spectrumMutex_;
    std::condition_variable_any spectrumWake_;
    SpectrumConfig spectrumConfig_;
    IqBlockQueue<std::int64_t> spectrumInput_{std::size_t{1} << 20,8192,spectrumPages};
    double spectrumRate_ = 0.0;
    double spectrumCenter_ = 0.0;
    std::uint64_t spectrumRevision_ = 0;
    std::uint64_t spectrumGapSamples_ = 0;
    std::uint64_t spectrumEpoch_=0, spectrumBase_=0, spectrumRfRevision_=0;
    bool spectrumHasBase_=false, spectrumFirstGap_=false, spectrumUnknown_=false;
    bool spectrumInputFinished_ = true;
    bool spectrumWorkerFinished_ = true;
    mutable std::mutex errorMutex_;
    std::string error_;
    // Serialize recording controls with seek/retune so a new recording cannot
    // begin between their continuity check and the actual source change.
    std::mutex recordingControlMutex_;
    std::atomic<std::uint64_t> iqSession_{0},audioSession_{0};
    double sourcePpm_ = 0.0;
    RecordingOptions recordingOptions_;
    WavRecorder iqRecorder_;
    WavRecorder audioRecorder_;
    std::mutex audioRouteMutex_;
    AudioRoute recordingRoute_ = AudioRoute::Mix;
    std::atomic<AudioRoute> monitorRoute_{AudioRoute::Mix};
    std::atomic<std::uint64_t> samplesRead_{0};
    std::atomic<std::uint64_t> samplesDropped_{0};
    std::shared_ptr<VstEffect> effect_;
    std::array<std::shared_ptr<VstEffect>, kMaxVfos> channelEffects_;
    std::atomic_uint effectMask_{0};
    std::mutex effectMutex_;
    std::atomic<std::uint64_t> spectrumFrames_{0};
    std::atomic<std::uint64_t> skippedFftWindows_{0};
    std::atomic<std::uint64_t> audioDropped_{0};
    std::atomic<std::uint64_t> mixDroppedFrames_{0}, spectrumQueueDropped_{0};
    std::atomic<double> dspLoad_{0.0};
    std::atomic<double> fftLoad_{0.0};
    std::atomic<double> fftFps_{0.0};
    std::atomic<double> fftMeasuredAt_{0.0};
};

} // namespace sdrx

