#pragma once
#include "app/UiText.h"

#include "config/AppConfig.h"
#include "core/ReceiverEngine.h"
#include "core/SoapySource.h"
#include "core/AorIqSource.h"
#include "dsp/SpectrumFrameCoalescer.h"
#include "dsp/SpectrumDensity.h"
#include "dsp/VectorAnalyzer.h"
#include "dsp/OfdmAnalyzer.h"
#include "plugin/PluginManager.h"
#include "app/ScanPolicy.h"
#include "core/SerialPort.h"
#include "app/RdsAfFollower.h"
#include "app/BandPlan.h"
#include "app/UdpMonitor.h"
#include "app/BroadcastSchedule.h"
#include "app/NearbyStations.h"
#include "core/BurstCapture.h"
#include "core/IqTrigger.h"

#include <QObject>
#include <QFutureWatcher>
#include "radio/Transmit.h"
#include "radio/Navigation.h"
#include <QFile>
#include <QProcess>
#include <QImage>
#include <deque>
#include <QPointer>
#include <QNetworkReply>
#include <QStringList>
#include <QTimer>
#include <QElapsedTimer>
#include <QUrl>
#include <QVariantList>
#include <atomic>
#include <memory>
#include <vector>

namespace sdrx {
class GeoService;
class McpServer;
class SpectrumItem;
class AudioAnalyzerModel;
class SpectrumMonitor;
class CatSerial;
class RigControl;
struct RigReceiver;
namespace radio { class Rotator; class AprsNetwork; }
class ShuttleDial;
class StationInstruments;
class AppController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString appName READ appName CONSTANT)
    Q_PROPERTY(QString uiLanguage READ uiLanguage NOTIFY languageChanged)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QVariantMap ifOptions READ ifOptions NOTIFY settingsChanged)
    Q_PROPERTY(int analysisInput READ analysisInput WRITE setAnalysisInput NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap probeFrame READ probeFrame NOTIFY probeChanged)
    Q_PROPERTY(QVariantMap snrLog READ snrLog NOTIFY snrChanged)
    Q_PROPERTY(double integrationSeconds READ integrationSeconds NOTIFY probeChanged)
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList bandPlan READ bandPlan NOTIFY bandPlanChanged)
    Q_PROPERTY(int bandCount READ bandCount NOTIFY bandPlanChanged)
    Q_PROPERTY(bool bandTransferActive READ bandTransferActive NOTIFY bandTransferChanged)
    Q_PROPERTY(quint64 bandRevision READ bandRevision NOTIFY bandPlanChanged)
    Q_PROPERTY(QVariantList spectrumBandLabels READ spectrumBandLabels NOTIFY bandPlanChanged)
    Q_PROPERTY(QString bandPlanStatus READ bandPlanStatus NOTIFY bandPlanChanged)
    Q_PROPERTY(QVariantMap targetDetails READ targetDetails NOTIFY targetDetailsChanged)
    Q_PROPERTY(QVariantList satelliteDownlinks READ satelliteDownlinks NOTIFY satelliteCatalogChanged)
    Q_PROPERTY(QString satelliteCatalogStatus READ satelliteCatalogStatus NOTIFY satelliteCatalogChanged)
    Q_PROPERTY(bool satelliteCatalogBusy READ satelliteCatalogBusy NOTIFY satelliteCatalogChanged)
    Q_PROPERTY(QObject* nearby READ nearbyStations CONSTANT)
    Q_PROPERTY(QObject* audioAnalyzer READ audioAnalyzer CONSTANT)
    Q_PROPERTY(QObject* spectrumMonitor READ spectrumMonitor CONSTANT)
    Q_PROPERTY(QString scheduleStatus READ scheduleStatus NOTIFY bandPlanChanged)
    Q_PROPERTY(QString overview READ overview NOTIFY overviewChanged)
    Q_PROPERTY(QVariantMap burstCapture READ burstCapture NOTIFY statsChanged)
    Q_PROPERTY(bool bankActive READ bankActive NOTIFY statsChanged)
    Q_PROPERTY(QString bankStatus READ bankStatus NOTIFY statsChanged)
    Q_PROPERTY(QStringList sourceModes READ sourceModes NOTIFY localizedModelsChanged)
    Q_PROPERTY(QString sourceId READ sourceId NOTIFY sourceChanged)
    Q_PROPERTY(int sourceChoiceIndex READ sourceChoiceIndex NOTIFY sourceChanged)
    Q_PROPERTY(bool reconnectPending READ reconnectPending NOTIFY statsChanged)
    Q_PROPERTY(bool networkSource READ networkSource NOTIFY sourceChanged)
    Q_PROPERTY(QVariantMap frontendOptions READ frontendOptions NOTIFY frontendChanged)
    Q_PROPERTY(QVariantMap frontendStatus READ frontendStatus NOTIFY statsChanged)
    Q_PROPERTY(int sourceIndex READ sourceIndex WRITE setSourceIndex NOTIFY sourceChanged)
    Q_PROPERTY(bool receiveReady READ receiveReady NOTIFY statsChanged)
    Q_PROPERTY(bool sampleRatePending READ sampleRatePending NOTIFY statsChanged)
    Q_PROPERTY(QVariantMap rtlTcpSettings READ rtlTcpSettings NOTIFY sourceChanged)
    Q_PROPERTY(QString rtlTcpStatus READ rtlTcpStatus NOTIFY statsChanged)
    Q_PROPERTY(QString sourceName READ sourceName NOTIFY sourceChanged)
    Q_PROPERTY(QString wavPath READ wavPath NOTIFY sourceChanged)
    Q_PROPERTY(double sampleRate READ sampleRate NOTIFY sourceChanged)
    Q_PROPERTY(double requestedSampleRate READ requestedSampleRate WRITE setRequestedSampleRate NOTIFY sourceChanged)
    Q_PROPERTY(QStringList demoModes READ demoModes NOTIFY localizedModelsChanged)
    Q_PROPERTY(int demoIndex READ demoIndex WRITE setDemoIndex NOTIFY sourceChanged)
    Q_PROPERTY(double demoStationHz READ demoStationHz NOTIFY sourceChanged)
    Q_PROPERTY(QStringList deviceNames READ deviceNames NOTIFY devicesChanged)
    Q_PROPERTY(int deviceIndex READ deviceIndex WRITE setDeviceIndex NOTIFY devicesChanged)
    Q_PROPERTY(QString deviceStatus READ deviceStatus NOTIFY devicesChanged)
    Q_PROPERTY(bool deviceRefreshBusy READ deviceRefreshBusy NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList deviceSampleRates READ deviceSampleRates NOTIFY devicesChanged)
    Q_PROPERTY(QVariantMap devicePanel READ devicePanel NOTIFY devicesChanged)
    Q_PROPERTY(double deviceGainMin READ deviceGainMin NOTIFY devicesChanged)
    Q_PROPERTY(double deviceGainMax READ deviceGainMax NOTIFY devicesChanged)
    Q_PROPERTY(double deviceGainStep READ deviceGainStep NOTIFY devicesChanged)
    Q_PROPERTY(bool deviceGainSupported READ deviceGainSupported NOTIFY devicesChanged)
    Q_PROPERTY(bool hardwareAgcSupported READ hardwareAgcSupported NOTIFY devicesChanged)
    Q_PROPERTY(bool devicePpmSupported READ devicePpmSupported NOTIFY devicesChanged)
    Q_PROPERTY(bool directSamplingSupported READ directSamplingSupported NOTIFY devicesChanged)
    Q_PROPERTY(bool rtlAgcSupported READ rtlAgcSupported NOTIFY devicesChanged)
    Q_PROPERTY(bool offsetTuningSupported READ offsetTuningSupported NOTIFY devicesChanged)
    Q_PROPERTY(bool biasTeeSupported READ biasTeeSupported NOTIFY devicesChanged)
    Q_PROPERTY(QString deviceArguments READ deviceArguments NOTIFY devicesChanged)
    Q_PROPERTY(QString remoteAddress READ remoteAddress WRITE setRemoteAddress NOTIFY devicesChanged)
    Q_PROPERTY(QString remoteFilter READ remoteFilter NOTIFY devicesChanged)
    Q_PROPERTY(bool freeTuning READ freeTuning WRITE setFreeTuning NOTIFY tuningChanged)
    Q_PROPERTY(double deviceGain READ deviceGain WRITE setDeviceGain NOTIFY devicesChanged)
    Q_PROPERTY(double devicePpm READ devicePpm WRITE setDevicePpm NOTIFY devicesChanged)
    Q_PROPERTY(bool hardwareAgc READ hardwareAgc WRITE setHardwareAgc NOTIFY devicesChanged)
    Q_PROPERTY(double centerFrequency READ centerFrequency WRITE setCenterFrequency NOTIFY tuningChanged)
    Q_PROPERTY(double tunedOffset READ tunedOffset WRITE setTunedOffset NOTIFY tuningChanged)
    Q_PROPERTY(QVariantList vfos READ vfos NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap powerCalibration READ powerCalibration NOTIFY powerCalibrationChanged)
    Q_PROPERTY(QVariantList powerReferencePoints READ powerReferencePoints NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList powerHistory READ powerHistory NOTIFY signalChanged)
    Q_PROPERTY(QVariantMap activeMeter READ activeMeter NOTIFY signalChanged)
    Q_PROPERTY(int activeVfo READ activeVfo WRITE setActiveVfo NOTIFY settingsChanged)
    Q_PROPERTY(double activeFrequency READ activeFrequency WRITE setActiveFrequency NOTIFY settingsChanged)
    Q_PROPERTY(int activeMode READ activeMode WRITE setActiveMode NOTIFY settingsChanged)
    Q_PROPERTY(double activeBandwidth READ activeBandwidth WRITE setActiveBandwidth NOTIFY settingsChanged)
    Q_PROPERTY(double tunedFrequency READ tunedFrequency WRITE setTunedFrequency NOTIFY tuningChanged)
    Q_PROPERTY(double frequencyStep READ frequencyStep WRITE setFrequencyStep NOTIFY tuningChanged)
    Q_PROPERTY(QStringList demodModes READ demodModes NOTIFY pluginCatalogChanged)
    Q_PROPERTY(QVariantList pluginCatalog READ pluginCatalog NOTIFY diagnosticsChanged)
    Q_PROPERTY(bool pluginScanBusy READ pluginScanBusy NOTIFY pluginCatalogChanged)
    Q_PROPERTY(int demodIndex READ demodIndex WRITE setDemodIndex NOTIFY demodChanged)
    Q_PROPERTY(double bandwidthHz READ bandwidthHz WRITE setBandwidthHz NOTIFY demodChanged)
    Q_PROPERTY(double maxBandwidthHz READ maxBandwidthHz NOTIFY sourceChanged)
    Q_PROPERTY(double minSplitFraction READ minSplitFraction CONSTANT)
    Q_PROPERTY(double maxSplitFraction READ maxSplitFraction CONSTANT)
    Q_PROPERTY(double splitStep READ splitStep CONSTANT)
    Q_PROPERTY(int bandwidthStepHz READ bandwidthStepHz CONSTANT)
    Q_PROPERTY(bool deemphasis READ deemphasis WRITE setDeemphasis NOTIFY demodChanged)
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY audioChanged)
    Q_PROPERTY(double squelchDb READ squelchDb WRITE setSquelchDb NOTIFY settingsChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY audioChanged)
    Q_PROPERTY(bool agcEnabled READ agcEnabled WRITE setAgcEnabled NOTIFY audioChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(bool audioRunning READ audioRunning NOTIFY statsChanged)
    Q_PROPERTY(QVariantList audioOutputs READ audioOutputs NOTIFY audioOutputsChanged)
    Q_PROPERTY(QString audioDevice READ audioDevice NOTIFY statsChanged)
    Q_PROPERTY(QString audioError READ audioError NOTIFY statsChanged)
    Q_PROPERTY(double signalDbfs READ signalDbfs NOTIFY signalChanged)
    Q_PROPERTY(bool squelchOpen READ squelchOpen NOTIFY signalChanged)
    Q_PROPERTY(bool stereoLocked READ stereoLocked NOTIFY statsChanged)
    Q_PROPERTY(double stereoBlend READ stereoBlend NOTIFY statsChanged)
    Q_PROPERTY(bool secondaryActive READ secondaryActive NOTIFY statsChanged)
    Q_PROPERTY(double secondaryPowerDb READ secondaryPowerDb NOTIFY statsChanged)
    Q_PROPERTY(bool secondarySquelchOpen READ secondarySquelchOpen NOTIFY statsChanged)
    Q_PROPERTY(QString secondaryStatus READ secondaryStatus NOTIFY statsChanged)
    Q_PROPERTY(QString rdsStatus READ rdsStatus NOTIFY statsChanged)
    Q_PROPERTY(QString rdsStation READ rdsStation NOTIFY statsChanged)
    Q_PROPERTY(QString rdsText READ rdsText NOTIFY statsChanged)
    Q_PROPERTY(bool rdsSynced READ rdsSynced NOTIFY statsChanged)
    Q_PROPERTY(QString signalSuggestion READ signalSuggestion NOTIFY statsChanged)
    Q_PROPERTY(double fftFps READ fftFps NOTIFY statsChanged)
    Q_PROPERTY(double spectrumFps READ spectrumFps NOTIFY statsChanged)
    Q_PROPERTY(double dspLoad READ dspLoad NOTIFY statsChanged)
    Q_PROPERTY(double fftLoad READ fftLoad NOTIFY statsChanged)
    Q_PROPERTY(double ringFill READ ringFill NOTIFY statsChanged)
    Q_PROPERTY(double droppedSamples READ droppedSamples NOTIFY statsChanged)
    Q_PROPERTY(qulonglong sourceOverflows READ sourceOverflows NOTIFY statsChanged)
    Q_PROPERTY(double audioUnderruns READ audioUnderruns NOTIFY statsChanged)
    Q_PROPERTY(double audioBufferMs READ audioBufferMs NOTIFY statsChanged)
    Q_PROPERTY(QString statsText READ statsText NOTIFY statsChanged)
    Q_PROPERTY(QString diagnosticsText READ diagnosticsText NOTIFY diagnosticsChanged)
    Q_PROPERTY(QVariantMap receiverCheck READ receiverCheck NOTIFY statsChanged)
    Q_PROPERTY(QVariantMap dualStatus READ dualStatus NOTIFY statsChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY diagnosticsChanged)
    Q_PROPERTY(QString sharpStatus READ sharpStatus NOTIFY sharpStatusChanged)
    Q_PROPERTY(QString pluginSummary READ pluginSummary NOTIFY diagnosticsChanged)
    Q_PROPERTY(QString configPath READ configPath CONSTANT)
    Q_PROPERTY(QString logPath READ logPath CONSTANT)
    Q_PROPERTY(double dbMin READ dbMin WRITE setDbMin NOTIFY displayChanged)
    Q_PROPERTY(double dbMax READ dbMax WRITE setDbMax NOTIFY displayChanged)
    Q_PROPERTY(int colormap READ colormap WRITE setColormap NOTIFY displayChanged)
    Q_PROPERTY(int fftSize READ fftSize WRITE setFftSize NOTIFY displayChanged)
    Q_PROPERTY(double smoothing READ smoothing WRITE setSmoothing NOTIFY displayChanged)
    Q_PROPERTY(double minimumZoom READ minimumZoom NOTIFY sourceChanged)
    Q_PROPERTY(double maximumZoom READ maximumZoom CONSTANT)
    Q_PROPERTY(double zoom READ zoom WRITE setZoom NOTIFY displayChanged)
    Q_PROPERTY(double viewOffset READ viewOffset WRITE setViewOffset NOTIFY displayChanged)
    Q_PROPERTY(bool peakHold READ peakHold WRITE setPeakHold NOTIFY displayChanged)
    Q_PROPERTY(bool waterfallPaused READ waterfallPaused WRITE setWaterfallPaused NOTIFY displayChanged)
    Q_PROPERTY(double waterfallRate READ waterfallRate WRITE setWaterfallRate NOTIFY displayChanged)
    Q_PROPERTY(int maxManualRefreshRate READ maxManualRefreshRate CONSTANT)
    Q_PROPERTY(double splitFraction READ splitFraction WRITE setSplitFraction NOTIFY displayChanged)
    Q_PROPERTY(bool recordingAudio READ recordingAudio NOTIFY recordingChanged)
    Q_PROPERTY(bool recordingIq READ recordingIq NOTIFY recordingChanged)
    Q_PROPERTY(QString recordingDirectory READ recordingDirectory NOTIFY settingsChanged)
    Q_PROPERTY(QString recordingStatus READ recordingStatus NOTIFY recordingChanged)
    Q_PROPERTY(QVariantMap replayState READ replayState NOTIFY statsChanged)
    Q_PROPERTY(QVariantMap recordingProgress READ recordingProgress NOTIFY statsChanged)
    Q_PROPERTY(QVariantList rxModules READ rxModules NOTIFY localizedModelsChanged)
    Q_PROPERTY(QVariantList txModules READ txModules NOTIFY localizedModelsChanged)
    Q_PROPERTY(QVariantMap audioEffect READ audioEffect NOTIFY audioEffectChanged)
    Q_PROPERTY(QVariantMap packetTrial READ packetTrial NOTIFY packetTrialChanged)
    Q_PROPERTY(QVariantMap passTracking READ passTracking NOTIFY passTrackingChanged)
    Q_PROPERTY(QObject* geo READ geo CONSTANT)
    Q_PROPERTY(QObject* mcp READ mcp CONSTANT)
    Q_PROPERTY(QObject* aprsNetwork READ aprsNetwork CONSTANT)
    Q_PROPERTY(QObject* shuttle READ shuttle CONSTANT)
    Q_PROPERTY(QObject* instruments READ instruments CONSTANT)
    Q_PROPERTY(QObject* rotator READ rotator CONSTANT)
    Q_PROPERTY(QVariantList radioChannels READ radioChannels NOTIFY statsChanged)
    Q_PROPERTY(QVariantMap txState READ txState NOTIFY txChanged)
    Q_PROPERTY(QVariantMap rigControl READ rigControl NOTIFY catChanged)
    Q_PROPERTY(QStringList catPorts READ catPorts NOTIFY catChanged)
    Q_PROPERTY(QString catPort READ catPort WRITE setCatPort NOTIFY catChanged)
    Q_PROPERTY(bool catConnected READ catConnected NOTIFY catChanged)
    Q_PROPERTY(QString catStatus READ catStatus NOTIFY catChanged)
    Q_PROPERTY(QVariantList bookmarks READ bookmarks NOTIFY bookmarksChanged)
    Q_PROPERTY(bool scanning READ scanning WRITE setScanning NOTIFY scanningChanged)
    Q_PROPERTY(QString scanStatus READ scanStatus NOTIFY scanningChanged)
    Q_PROPERTY(bool scanRecordOnHit READ scanRecordOnHit WRITE setScanRecordOnHit NOTIFY scanningChanged)
    Q_PROPERTY(double scanHoldSeconds READ scanHoldSeconds WRITE setScanHoldSeconds NOTIFY scanningChanged)
    Q_PROPERTY(int scanMode READ scanMode WRITE setScanMode NOTIFY scanningChanged)
    Q_PROPERTY(double scanStartHz READ scanStartHz NOTIFY scanningChanged)
    Q_PROPERTY(double scanEndHz READ scanEndHz NOTIFY scanningChanged)
    Q_PROPERTY(double scanStepHz READ scanStepHz NOTIFY scanningChanged)
    Q_PROPERTY(double playbackPosition READ playbackPosition NOTIFY statsChanged)
    Q_PROPERTY(double playbackDuration READ playbackDuration NOTIFY statsChanged)
    Q_PROPERTY(QString playbackIqStatus READ playbackIqStatus NOTIFY sourceChanged)
    Q_PROPERTY(QString sourceWarning READ sourceWarning NOTIFY settingsChanged)
    Q_PROPERTY(QString configWarning READ configWarning NOTIFY localizedModelsChanged)

public:
    AppController(QString configDirectory, QString logDirectory, QObject* parent = nullptr, bool enableAudio = true,
                  bool inspectOnly = false);
    ~AppController() override;
    QString appName() const { return QStringLiteral("SDRX"); }
    QString version() const;
    QVariantMap settings() const;
    QVariantList bandPlan() const { return bandPlan_.toVariantList(); }
    quint64 bandRevision() const {return bandRevision_;}
    Q_INVOKABLE QVariantList visibleBandLabels(double left,double right,int budget) const;
    QVariantList spectrumBandLabels() const;
    Q_INVOKABLE QString describeBand(double hz) const;
    QString bandPlanStatus() const { return bandPlanStatus_.text(); }
    QVariantMap targetDetails() const { return targetDetails_; }
    Q_INVOKABLE void lookupTarget(const QString& kind,const QString& id,const QString& call);
    QVariantList satelliteDownlinks() const { return downlinks_; }
    QString satelliteCatalogStatus() const { return catalogStatus_; }
    bool satelliteCatalogBusy() const { return catalogBusy_; }
    Q_INVOKABLE QVariantMap analyzeTdoa(const QVariantList& stations, bool commonClock) const;
    Q_INVOKABLE void fetchAptOrbit(unsigned norad, const QString& utc);
    Q_INVOKABLE void fetchDownlinks(unsigned norad);
    NearbyStations* nearbyStations() const { return nearby_; }
    QObject* audioAnalyzer() const;
    QObject* spectrumMonitor() const;
    QString scheduleStatus() const { return scheduleStatus_; }
    QString overview() const { return overview_; }
    QVariantMap burstCapture() const;
    Q_INVOKABLE QVariantMap frozenTiming() const;
    Q_INVOKABLE QVariantMap sliceProbe(bool freeze,bool fsk,double threshold,double baud);
    Q_INVOKABLE void configureZoom(double offset, double span, double rbw, double vbw, int detector, int measurement=0);
    Q_INVOKABLE void configureVector(int mode, double baud, bool equalize,const QVariantMap& options={});
    Q_INVOKABLE bool configureOfdm(int useful,int divisor,int lag,const QVariantMap& options={});
    Q_INVOKABLE QVariantMap ofdmCarrier(int bin) const;
    Q_INVOKABLE QVariantMap inspectScf(int column,int row) const;
    Q_INVOKABLE QVariantList scfSlice(int index,bool column,bool coherence) const;
    Q_INVOKABLE bool exportScf(const QUrl& path) const;
    Q_INVOKABLE void holdInstrument(bool hold);
    Q_INVOKABLE bool exportInstrument(const QUrl& path) const;
    Q_INVOKABLE QVariantMap bitErrors(const QString& received,const QString& known,int frameBits) const;
    Q_INVOKABLE QVariantMap matchVector(const QString& known,int training,int frameBits) const;
    bool bankActive() const { return bankJob_.isRunning(); }
    QString bankStatus() const { return bankStatus_; }
    Q_PROPERTY(QString trunkStatus READ trunkStatus NOTIFY statsChanged)
    Q_PROPERTY(bool followingP25 READ followingP25 NOTIFY statsChanged)
    int trunkPort() const;
    QString trunkStatus() const {return trunkStatus_;}
    bool followingP25() const {return trunkControl_>=0;}
    Q_INVOKABLE bool followP25(bool enabled,int group,const QString& voiceDevice={},int rate=1024000);
    Q_INVOKABLE bool followExternalTrunk(const QString& protocol, const QString& system, int port, int group);
    Q_INVOKABLE bool followTrunkSystem(const QString& system,int group,const QUrl& channelMap);
    Q_INVOKABLE bool recordBank(bool enabled,int count,double spacing,const QString& mode);
    QVariantMap dualStatus() const;
    Q_INVOKABLE bool captureDual(const QUrl& path);
    Q_INVOKABLE void cancelDual();
    Q_INVOKABLE bool armTrigger(int track,int edge,double threshold,int widthUs,int holdMs,bool single);
    Q_INVOKABLE void stopTrigger();
    Q_INVOKABLE QVariantMap triggerView(double cursor,int zoom) const;
    Q_INVOKABLE bool exportTrigger(const QUrl& path);
    Q_INVOKABLE void cancelTriggerExport();
    Q_INVOKABLE bool armBursts(bool enable,const QString& mode,int margin,int limit);
    Q_INVOKABLE void fetchBroadcastSchedule(bool mirror=false);
    Q_INVOKABLE bool importBroadcastSchedule(const QUrl& file);
    QStringList sourceModes() const;
    int sourceIndex() const;
    QString sourceId() const;
    int sourceChoiceIndex() const;
    bool reconnectPending() const { return retryTimer_.isActive(); }
    bool networkSource() const { const int index = sourceIndex(); return (index >= 3 && index <= 5) || index >= 10; }
    QVariantMap frontendOptions() const;
    QVariantMap frontendStatus() const;
    Q_INVOKABLE void selectSource(int choice);
    Q_INVOKABLE bool setFrontendOption(const QString& key, const QVariant& value);
    Q_INVOKABLE void refreshFrontend();
    bool receiveReady() const { return running_ && lastStats_.sourceReady; }
    bool sampleRatePending() const { return config_.source.streamDeterminesRate() && !receiveReady(); }
    QVariantMap rtlTcpSettings() const;
    QString rtlTcpStatus() const;
    QString sourceName() const;
    QString wavPath() const;
    double sampleRate() const;
    double requestedSampleRate() const {
        return sourceIndex() == 2 && config_.source.soapy_sample_rate > 0.0
            ? config_.source.soapy_sample_rate : config_.source.sample_rate;
    }
    QStringList demoModes() const;
    int demoIndex() const { return config_.demo_index; }
    QStringList deviceNames() const;
    int deviceIndex() const { return deviceIndex_; }
    QString deviceStatus() const { return deviceStatus_.text(); }
    QVariantList deviceSampleRates() const;
    double deviceGainMin() const { return deviceCapabilities_.gainMinimum; }
    double deviceGainMax() const { return deviceCapabilities_.gainMaximum; }
    double deviceGainStep() const { return deviceCapabilities_.gainStep > 0.0 ? deviceCapabilities_.gainStep : 0.1; }
    bool deviceGainSupported() const { return deviceCapabilities_.known && deviceCapabilities_.gainSupported; }
    bool hardwareAgcSupported() const { return deviceCapabilities_.known && deviceCapabilities_.agcSupported; }
    bool devicePpmSupported() const { return deviceCapabilities_.known && deviceCapabilities_.ppmSupported; }
    bool directSamplingSupported() const { return deviceCapabilities_.known && deviceCapabilities_.directSamplingSupported; }
    bool rtlAgcSupported() const { return deviceCapabilities_.known && deviceCapabilities_.rtlAgcSupported; }
    bool offsetTuningSupported() const { return deviceCapabilities_.known && deviceCapabilities_.offsetTuningSupported; }
    bool biasTeeSupported() const { return deviceCapabilities_.known && deviceCapabilities_.biasTeeSupported; }
    QString deviceArguments() const { return QString::fromStdString(config_.source.device_args); }
    QString remoteAddress() const { return remoteAddress_; }
    QString remoteFilter() const;
    bool freeTuning() const;
    double deviceGain() const { return config_.source.device_gain; }
    double devicePpm() const { return sourceIndex() == 3 ? config_.source.rtlTcp.ppm : config_.source.device_ppm; }
    bool hardwareAgc() const { return config_.source.hardware_agc; }
    double centerFrequency() const { return config_.source.center_frequency; }
    double tunedOffset() const { return config_.demod.offset_hz; }
    double tunedFrequency() const { return centerFrequency() + tunedOffset(); }
    double frequencyStep() const { return config_.frequency_step; }
    QStringList demodModes() const;
    int demodIndex() const;
    double bandwidthHz() const { return config_.demod.bandwidth_hz; }
    double maxBandwidthHz() const { return maximumBandwidth(tuningLimitRate()); }
    Q_INVOKABLE double minimumBandwidthHz(const QString& mode,double rate) const {
        return minimumBandwidth(mode.toStdString(),rate);
    }
    double minSplitFraction() const { return kMinSplitFraction; }
    double maxSplitFraction() const { return kMaxSplitFraction; }
    double splitStep() const { return kSplitStep; }
    int bandwidthStepHz() const { return kBandwidthStepHz; }
    bool deemphasis() const { return config_.audio.deemphasis; }
    double volume() const { return config_.audio.volume; }
    double squelchDb() const { return activeVfo() ? config_.auxiliary(activeVfo()).squelch_db : config_.audio.squelch_db; }
    bool muted() const { return config_.audio.muted; }
    bool agcEnabled() const { return config_.audio.agc_enabled; }
    bool running() const { return running_; }
    bool audioRunning() const { return lastStats_.audioRunning; }
    QVariantList audioOutputs() const { return audioOutputs_; }
    Q_INVOKABLE void refreshAudioOutputs();
    Q_INVOKABLE bool learnAgcThreshold();
    QString audioDevice() const;
    QString audioError() const;
    double signalDbfs() const { return signalDbfs_; }
    bool squelchOpen() const { return lastStats_.squelchOpen; }
    bool stereoLocked() const { return lastStats_.stereoLocked; }
    double stereoBlend() const { return lastStats_.stereoBlend; }
    bool secondaryActive() const { return lastStats_.secondaryEnabled; }
    double secondaryPowerDb() const { return lastStats_.secondaryPowerDb; }
    bool secondarySquelchOpen() const { return lastStats_.secondarySquelchOpen; }
    QString secondaryStatus() const;
    QString rdsStatus() const;
    QString rdsStation() const { return QString::fromStdString(lastStats_.rds.programService); }
    QString rdsText() const { return QString::fromStdString(lastStats_.rds.radioText); }
    bool rdsSynced() const { return lastStats_.rds.synced; }
    QString signalSuggestion() const;
    double fftFps() const { return lastStats_.fftFps; }
    double spectrumFps() const { return lastStats_.spectrumCadence.fps; }
    double dspLoad() const { return lastStats_.dspLoadPercent; }
    double fftLoad() const { return lastStats_.fftLoadPercent; }
    double ringFill() const { return lastStats_.ringFillPercent; }
    double droppedSamples() const { return static_cast<double>(lastStats_.samplesDropped); }
    qulonglong sourceOverflows() const { return lastStats_.sourceOverflows; }
    const EngineStats& receiverStats() const { return lastStats_; }
    std::vector<PluginHealth> workerStats() const;
    bool gpuFftActive() const { return lastStats_.gpuFft; }
    int bankChannels() const { return lastStats_.bankChannels; }
    std::uint64_t spectrumFrames() const { return lastStats_.spectrumFrames; }
    std::uint64_t skippedFftWindows() const { return lastStats_.skippedFftWindows; }
    std::uint64_t spectrumQueueDropped() const { return lastStats_.spectrumQueueDropped; }
    std::uint64_t mixDroppedFrames() const { return lastStats_.mixDroppedFrames; }
    double audioUnderruns() const { return static_cast<double>(lastStats_.audioUnderruns); }
    double audioBufferMs() const { return lastStats_.audioBufferMs; }
    QString statsText() const { return statsText_; }
    QString diagnosticsText() const { return diagnosticsText_; }
    QString logText() const { return logText_; }
    Q_INVOKABLE bool openSharpPanel(const QUrl& plugin, const QUrl& dependencies);
    QString sharpStatus() const {return sharpStatus_;}
    QString pluginSummary() const { return pluginSummary_; }
    QVariantList pluginCatalog() const;
    bool pluginScanBusy() const { return pluginScanBusy_; }
    Q_INVOKABLE bool setPluginEnabled(const QString& file,bool enable);
    QString configPath() const { return configPath_; }
    QString logPath() const { return logPath_; }
    double dbMin() const { return config_.display.db_min; }
    double dbMax() const { return config_.display.db_max; }
    int colormap() const { return config_.display.colormap; }
    int fftSize() const { return static_cast<int>(config_.display.fft_size); }
    double smoothing() const { return config_.display.smoothing; }
    double minimumZoom() const { return minimumSpectrumZoom(sampleRate()); }
    double maximumZoom() const { return kMaxSpectrumZoom; }
    double zoom() const { return effectiveSpectrumZoom(config_.display.zoom, sampleRate()); }
    double viewOffset() const { return config_.display.view_offset_hz; }
    bool peakHold() const { return config_.display.peak_hold; }
    bool waterfallPaused() const { return waterfallPaused_; }
    int maxManualRefreshRate() const { return kMaxDisplayRefreshRate; }
    double waterfallRate() const { return config_.display.waterfall_rate; }
    double splitFraction() const { return config_.display.split_fraction; }
    bool recordingAudio() const { return lastStats_.audioRecording; }
    bool recordingIq() const { return lastStats_.iqRecording; }
    QString recordingDirectory() const;
    QString recordingStatus() const { return uiText(recordingStatus_.toUtf8().constData()); }
    QVariantMap recordingProgress() const;
    QStringList catPorts() const { return catPorts_; }
    QString catPort() const;
    void setCatPort(const QString& port);
    bool catConnected() const;
    QString catStatus() const { return catStatus_; }
    Q_INVOKABLE void refreshCatPorts();
    Q_INVOKABLE void toggleCat();
    Q_INVOKABLE QVariantMap aircraftLook(double siteLat,double siteLon,double lat,double lon,double altitudeFt) const;
    Q_INVOKABLE QVariantMap observeSky(const QString& target,double lat,double lon,double ra,double dec) const;
    Q_INVOKABLE QVariantMap sampleMapOrbit(double siteLat,double siteLon) const;
    Q_INVOKABLE QVariantMap observeSatellite(const QString& tle,double lat,double lon,double hz,bool forecast) const;
    Q_PROPERTY(int effectRoute READ effectRoute WRITE setEffectRoute NOTIFY audioEffectChanged)
    int effectRoute() const { return effectRoute_; }
    void setEffectRoute(int id);
    QVariantMap audioEffect() const;
    Q_INVOKABLE bool loadAudioEffect(const QUrl& url);
    Q_INVOKABLE void unloadAudioEffect();
    Q_INVOKABLE void bypassAudioEffect(bool enabled);
    Q_INVOKABLE bool setEffectParameter(int index, double value);
    QVariantMap packetTrial() const { return trialState_; }
    Q_INVOKABLE bool startPacketTrial(int count, double snr, int seed);
    Q_INVOKABLE void cancelPacketTrial() { trialCancel_ = true; }
    QVariantMap passTracking() const;
    Q_INVOKABLE bool startPassTracking(const QString& tle, double lat, double lon, double nominal, int bookmark);
    Q_INVOKABLE void stopPassTracking();
    QObject* rotator() const;
    QObject* shuttle() const;
    QObject* geo() const;
    QObject* mcp() const;
    QObject* aprsNetwork() const;
    QObject* instruments() const;
    QVariantList rxModules() const;
    QVariantList txModules() const;
    QVariantList radioChannels() const;
    QVariantMap txState() const;
    Q_INVOKABLE bool mountReceiver(const QString& key, bool newChannel, double baud, double shift, bool reverse, const QVariantMap& beacon = {});
    Q_INVOKABLE void unmountReceiver(int id);
    Q_INVOKABLE QVariantMap matchAptTle(const QUrl& file, unsigned norad, const QString& utc) const;
    Q_INVOKABLE QString aptTimeEstimate(int id) const;
    Q_INVOKABLE QImage aptSnapshot(int id) const;
    Q_INVOKABLE QString radioPicture(int id) const;
    Q_INVOKABLE bool logContact(const QString& station,const QString& call,const QString& band,const QString& mode,double hz,const QString& utc,bool swl);
    Q_INVOKABLE bool saveAptImage(int id, const QUrl& path);
    Q_INVOKABLE bool addTxChannel(const QString& key, const QVariantMap& options);
    Q_INVOKABLE void removeTxChannel(int index);
    Q_INVOKABLE bool runTransmitter(const QString& output, const QVariantMap& options);
    Q_INVOKABLE void stopTransmitter();
    Q_INVOKABLE bool armPtt(bool enable);
    Q_INVOKABLE bool armRemotePtt(const QVariantMap& options);
    Q_INVOKABLE void invalidatePtt();
    bool triggerRemotePtt();
    Q_INVOKABLE bool pressPtt(const QVariantMap& options);
    Q_INVOKABLE void releasePtt();
    Q_INVOKABLE bool connectPaddle(const QString& port);
    Q_INVOKABLE void setCwKey(bool down) { cwKey_->store(down && txBusy_,std::memory_order_relaxed); }
    Q_INVOKABLE void playTxFile();
    QVariantMap rigControl() const;
    RigReceiver rigReceiver();
    Q_INVOKABLE bool startRigControl(bool client, const QString& host, int port);
    Q_INVOKABLE void stopRigControl();
    QVariantList bookmarks() const;
    bool scanning() const { return scanning_; }
    QString scanStatus() const;
    bool scanRecordOnHit() const { return config_.scan.recordOnHit; }
    void setScanRecordOnHit(bool enabled) { if (config_.scan.recordOnHit!=enabled) { config_.scan.recordOnHit=enabled; scheduleSave(); emit scanningChanged(); } }
    double scanHoldSeconds() const { return config_.scan.holdSeconds; }
    int scanMode() const { return config_.scan.mode; }
    double scanStartHz() const { return config_.scan.startHz; }
    double scanEndHz() const { return config_.scan.endHz; }
    double scanStepHz() const { return config_.scan.stepHz; }
    double playbackPosition() const { return lastStats_.positionSeconds; }
    double playbackDuration() const { return lastStats_.durationSeconds; }
    QString playbackIqStatus() const;
    QString sourceWarning() const;
    QString configWarning() const { return uiText(configWarning_.c_str()); }
    QString uiLanguage() const { return QString::fromStdString(config_.display.language); }
    double uiScale() const { return config_.display.ui_scale; }
    QString uiFontFamily() const;

    Q_INVOKABLE int addVfo();
    Q_INVOKABLE bool removeVfo(int id);
    QVariantList vfos() const;
    std::shared_ptr<ReceiverBroadcast> broadcast() const { return feeds_; }
    QVariantList powerHistory() const { return powerHistory_; }
    QVariantMap activeMeter() const;
    QVariantMap powerCalibration() const;
    QVariantList powerReferencePoints() const;
    QVariantMap devicePanel() const;
    Q_INVOKABLE bool measurePowerReference(double referenceDbm);
    Q_INVOKABLE bool measurePowerReferenceWithDetails(double referenceDbm,const QVariantMap& details);
    Q_INVOKABLE void clearPowerReferences();
    int activeVfo() const { return config_.hasVfo(selectedVfo_) ? selectedVfo_ : 0; }
    double activeFrequency() const { return activeVfo() ? config_.auxiliary(activeVfo()).frequency : tunedFrequency(); }
    double activeBandwidth() const { return activeVfo() ? config_.auxiliary(activeVfo()).bandwidth_hz : bandwidthHz(); }
    int activeMode() const;
    QString activeModeName() const;
    QVariantMap ifOptions() const;
    Q_INVOKABLE bool setIfOption(const QString& key, const QVariant& value);
    Q_INVOKABLE bool editIfNotch(int index, double offsetHz, double widthHz, double depthDb, const QString& token = {});
    Q_INVOKABLE bool removeIfNotch(int index, const QString& token = {});
    Q_INVOKABLE void clearIfNotches();
    int analysisInput() const;
    void setAnalysisInput(int id);
    Q_INVOKABLE void selectProbe(int tap, bool integrate);
    Q_INVOKABLE void setIntegrationSeconds(double seconds);
    Q_INVOKABLE void resetProbe();
    Q_INVOKABLE void captureReference();
    Q_INVOKABLE bool tuneToProbePeak();
    Q_INVOKABLE bool toggleSnrLog();
    Q_INVOKABLE void setSnrInterval(double seconds);
    QVariantMap probeFrame() const { return probeFrame_; }
    QVariantMap snrLog() const;
    double integrationSeconds() const { return config_.integrationSeconds; }
    void setActiveVfo(int index);
    bool tuneActive(double hz);
    void setActiveFrequency(double hz);
    void setActiveMode(int index);
    void setActiveBandwidth(double hz);
    void setSourceIndex(int index);
    double demoStationHz() const;
    Q_INVOKABLE void recallDemoStation();
    void setDemoIndex(int index);
    void setDeviceIndex(int index);
    void setRequestedSampleRate(double value);
    void setDeviceGain(double value);
    void setDevicePpm(double value);
    void setHardwareAgc(bool value);
    void setCenterFrequency(double hz);
    void setTunedFrequency(double hz);
    void setTunedOffset(double hz);
    void setFrequencyStep(double value);
    void setDemodIndex(int index);
    void setBandwidthHz(double hz);
    void setDeemphasis(bool enabled);
    void setVolume(double value);
    void setSquelchDb(double value);
    void setMuted(bool value);
    void setAgcEnabled(bool value);
    void setDbMin(double value);
    void setDbMax(double value);
    void setColormap(int value);
    void setFftSize(int value);
    void setSmoothing(double value);
    void setZoom(double value);
    void setViewOffset(double value);
    void setPeakHold(bool value);
    void setWaterfallPaused(bool value);
    void setWaterfallRate(double value);
    void setSplitFraction(double value);
    void setScanning(bool value);
    void setScanHoldSeconds(double value);
    void setScanMode(int value);
    void setRemoteAddress(const QString& value);
    void setFreeTuning(bool value);

    Q_INVOKABLE void attachSpectrumItem(QObject* item);
    Q_INVOKABLE void attachWorkbenchWindow(QObject* window) { workbenchWindow_ = window; }
    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void toggleRunning();
    Q_INVOKABLE void tuneAt(double fraction);
    Q_INVOKABLE void tuneInWindow(double hz);
    Q_INVOKABLE void resizeActivePassband(double hz);
    Q_INVOKABLE void zoomAt(double factor, double fraction);
    Q_INVOKABLE void nudgeTuning(double deltaHz);
    Q_INVOKABLE void resetTuning();
    Q_INVOKABLE void centerView();
    Q_INVOKABLE void resetPeakHold();
    Q_INVOKABLE void resetDisplayLevels();
    Q_INVOKABLE void selectMode(const QString& mode);
    Q_INVOKABLE QVariantMap inspectIqFile(const QUrl& url) const;
    Q_INVOKABLE void loadWavFile(const QUrl& url, int channel = 0, int capture = -1);
    Q_PROPERTY(QStringList rawFormats READ rawFormats CONSTANT)
    QStringList rawFormats() const {
        QStringList result;
        for (const auto& format : iqSampleFormats) result << QString::fromLatin1(format.name.data(), format.name.size());
        return result;
    }
    Q_INVOKABLE bool loadRawFile(const QUrl& url, double sampleRate, double centerHz, const QString& format);
    Q_INVOKABLE bool loadRawFileText(const QUrl& url, const QString& sampleRate, const QString& center, const QString& format);
    Q_INVOKABLE bool loadSigMfFile(const QUrl& url, int channel = 0, int capture = -1);
    Q_INVOKABLE bool setSetting(const QString& key, const QVariant& value);
    Q_INVOKABLE bool setRecordingDirectory(const QUrl& url);
    Q_INVOKABLE bool applySecondaryFrequency(const QString& text);
    int bandCount() const {return int(bandPlan_.entries().size());}
    bool bandTransferActive() const {return bool(bandWrite_);}
    Q_INVOKABLE bool requestBandTransfer(const QUrl& url,bool importing);
    Q_INVOKABLE bool cancelBandTransfer();
    Q_INVOKABLE bool importBandPlan(const QUrl& url);
    Q_INVOKABLE bool exportBandPlan(const QUrl& url);
    Q_INVOKABLE void clearBandPlan();
    Q_INVOKABLE bool selectBand(int index);
    Q_INVOKABLE void seekPlayback(double seconds);
    Q_INVOKABLE void saveNow();
    Q_INVOKABLE void copyDiagnostics();
    QVariantMap receiverCheck() const;
    Q_INVOKABLE QVariantMap densityMeasurement(bool enabled, double threshold, double mask, double seconds, bool reset,
                                               double spacing=0, double adjacentWidth=0);
    Q_INVOKABLE bool saveReceiverCheck(const QUrl& file) const;
    Q_INVOKABLE void copyReceiverCheck() const;
    Q_INVOKABLE void openConfigFolder();
    Q_INVOKABLE void openLogFolder();
    Q_INVOKABLE bool applyCenterFrequency(const QString& text);
    Q_INVOKABLE bool applyTunedFrequency(const QString& text);
    Q_INVOKABLE QString formatFrequency(double hz) const;
    Q_INVOKABLE void setDiagnosticsActive(bool active);
    bool deviceRefreshBusy() const {return deviceRefreshing_;}
    Q_INVOKABLE void refreshDevices();
    Q_INVOKABLE bool configureRtlTcp(const QString& host, int port, const QString& rate,
                                     double gain, int ppm, bool tunerAgc);
    Q_INVOKABLE bool setHardwareInput(const QString& key, const QVariant& value);
    Q_INVOKABLE bool setRxBuffer(const QString& field, int value);
    Q_INVOKABLE bool applyDeviceAntenna(const QString& name);
    Q_INVOKABLE bool applyDeviceBandwidth(const QString& value);
    Q_INVOKABLE bool applyDeviceGainStage(const QString& name, double db);
    Q_INVOKABLE bool applyDeviceArguments(const QString& arguments);
    Q_INVOKABLE bool applyRemoteAddress(const QString& address);
    Q_INVOKABLE bool applySampleRate(const QString& text);
    Q_INVOKABLE void toggleAudioRecording();
    Q_INVOKABLE void toggleIqRecording();
    QVariantMap replayState() const;
    Q_INVOKABLE void enableReplay(bool enable);
    Q_INVOKABLE bool saveReplay();
    Q_INVOKABLE void cancelReplayExport();
    Q_INVOKABLE void playReplay();
    Q_INVOKABLE bool setDailyIqSchedule(int minute, int seconds);
    Q_INVOKABLE bool configureDaily(int minute,int seconds,const QString& frequency,int weekdays);
    Q_INVOKABLE QString previewScheduleOverlap(const QString& start,const QString& end,int minute,int seconds,int days) const;
    Q_INVOKABLE bool scheduleUtcWindow(const QString& start,const QString& end,const QString& frequency);
    Q_INVOKABLE void cancelUtcWindow();
    Q_INVOKABLE bool setDecoderPort(int port);
    Q_INVOKABLE bool scheduleIqRecording(int delaySeconds);
    Q_INVOKABLE void cancelIqSchedule();
    Q_INVOKABLE void openRecordingFolder();
    Q_INVOKABLE void addBookmark(const QString& name);
    Q_INVOKABLE bool saveBookmark(int index, const QString& name, const QString& group, const QString& frequency,
                                  const QString& offsetHz, const QString& mode, const QString& bandwidthHz,
                                  bool favorite, bool showOnSpectrum);
    Q_INVOKABLE void setBookmarkFavorite(int index, bool favorite);
    Q_INVOKABLE bool renameBookmark(int index, const QString& name);
    Q_INVOKABLE void removeBookmark(int index);
    Q_INVOKABLE void recallBookmark(int index);
    Q_INVOKABLE bool exportBookmarks(const QUrl& url);
    Q_INVOKABLE bool importBookmarks(const QUrl& url);
    Q_PROPERTY(QStringList workspaceNames READ workspaceNames NOTIFY workspacesChanged)
    Q_PROPERTY(QVariantList shortcuts READ shortcuts NOTIFY shortcutsChanged)
    QStringList workspaceNames() const;
    Q_INVOKABLE bool saveWorkspace(const QString& name, const QVariantMap& layout, bool replace = false);
    Q_INVOKABLE bool restoreWorkspace(const QString& name);
    QVariantList shortcuts() const;
    Q_INVOKABLE bool setShortcut(const QString& action, const QString& sequence);
    Q_INVOKABLE void skipScan();
    Q_INVOKABLE bool configureScanOptions(int dwellMs, int hangMs, bool peakSkip, bool autoMode, const QString& exclusions);
    Q_PROPERTY(QVariantMap scanOptions READ scanOptions NOTIFY scanningChanged)
    QVariantMap scanOptions() const;
    Q_INVOKABLE bool configureScanRange(const QString& start, const QString& end, const QString& step);
    enum class Unitless { Frequency, Hz };
    static bool parseFrequency(const QString& text, double* hz, Unitless units = Unitless::Frequency);
    Q_INVOKABLE QString frequencyPreview(const QString& text, bool step) const;
    static bool normalizeRemoteAddress(const QString& text, QString* normalized);

signals:
    void workspacesChanged();
    void workspaceRestored(const QVariantMap& layout);
    void shortcutsChanged();
    void independentReceiverRequested();
    void languageChanged();
    void localizedModelsChanged();
    void probeChanged();
    void snrChanged();
    void sourceChanged();
    void frontendChanged();
    void devicesChanged();
    void tuningChanged();
    void demodChanged();
    void audioOutputsChanged();
    void audioChanged();
    void displayChanged();
    void recordingChanged();
    void overviewChanged();
    void txChanged();
    void passTrackingChanged();
    void packetTrialChanged();
    void audioEffectChanged();
    void catChanged();
    void bookmarksChanged();
    void scanningChanged();
    void runningChanged();
    void statsChanged();
    void signalChanged();
    void diagnosticsChanged();
    void pluginCatalogChanged();
    void settingsChanged();
    void bandPlanChanged();
    void bandTransferChanged();
    void powerCalibrationChanged();
    void sharpStatusChanged();
    void satelliteCatalogChanged();
    void aptOrbitReady(unsigned norad, const QString& utc, const QVariantMap& result);
    void targetDetailsChanged();
    void errorOccurred(const QString& message);

private:
    void loadConfig();
    void createEngine();
    std::unique_ptr<ISampleSource> createFrontendSource();
    void selectSourceType(std::string_view id);
    void rememberSourceCenter();
    QString soapyDriverFilter() const;
    void syncFrontendFormat(double previousRate, bool previouslyReady);
    std::unique_ptr<ISampleSource> createFileSource(bool paced=true, std::optional<double>* recordedCenter=nullptr) const;
    void launchOverview();
    void initSchedules();
    bool saveSchedule(const QByteArray& bytes,const QString& description);
    IqProcessing inputProcessing() const;
    bool setInputProcessing(IqProcessing processing);
    void applyRecordingOptions();
    void initializeRecordingTimers();
    void dailyTick();
    void dailyTickAt(qint64 ms);
    std::string recordingSourceKey() const;
    QString missionSourceIdentity() const;
    QVariantList recordingJobs() const;
    QString scheduleOverlap() const;
    void finishDaily(const QString& message, const char* state="cancelled");
    void cancelDailyForSourceChange();
    std::pair<std::string,int> calibrationProfile() const;
    bool powerConditionsMatch() const;
    void cancelPowerMeasurement();
    void updatePowerMeasurement();
    struct PowerMeasurement {
        std::pair<std::string,int> profile;
        qint64 hz{};
        int vfo{}, mode{};
        double bandwidth{}, center{}, ppm{}, referenceDbm{};
        PowerReference point;
        int validDays=365;
        quint64 gaps{}, drops{}, overflows{}, generation{},revision{};
        QElapsedTimer clock;
    };
    std::optional<PowerMeasurement> powerMeasurement_;
    qint64 nextCurveCheck_=0;
    void initializeCat();
    void updateRecordingTimers();
    void destroyEngine();
    void applyDemodParams();
    double modeDefaultBandwidth(int index) const;
    bool applyChannel(int id, bool reportError, bool deferRoutes=false);
    void updateAudioRoutesAfterRemoval();
    bool applySecondaryParams(bool reportError = false);
    void applyDisplaySettings();
    SpectrumConfig spectrumConfig() const;
    void applySpectrumConfig();
    void rebuildSource();
    void scheduleSave();
    void saveConfig();
    void refreshStats();
    void updateProbeRouting();
    void pollProbes();
    void finishIfEdit();
    void clearProbeReading();
    void stopSnrLog();
    void recordSnr(const ProbeReading& reading, const ProbeSpectrum& spectrum);
    void updateProbeDisplay(const ProbeReading& reading, const ProbeSpectrum& spectrum);
    void renderZoom();
    void updateVector(ProbeReading reading);
    void updateOfdm(ProbeReading reading);
    void refreshInstrument();
    void runPendingInstrument();
    void refreshDiagnostics();
    void loadPlugins();
    void handleFrame(const std::shared_ptr<const SpectrumFrame>& frame);
    void clearBursts();
    void pollTrunk(); void clearTrunk();
    void postFrame(SpectrumFrameLease frame, std::uint64_t generation);
    void scanNext();
    void advanceScan();
    bool validateScanRange();
    void refreshDeviceCapabilities();
    struct DeviceScan {
        std::vector<SoapyDeviceInfo> found;
        SoapyCapabilities caps;
        std::string error,capError;
        bool probed=false;
    };
    static DeviceScan discover(const QString& driver,const QString& remote,const std::string& args,unsigned channel,bool probe);
    void applyDeviceScan(DeviceScan scan);
    void fitSelectedDevice();
    void enumerateDevices();
    void prepareSelectedDevice(bool resetControls = true);
    std::string gainBandKey(double hz) const;
    std::string gainBandKey() const { return gainBandKey(centerFrequency()); }
    void reportSourceFailure();
    void rememberBandGain();
    void restoreBandGain();
    void fitDeviceTuning();
    void resetDeviceControls();
    void readBackDeviceSettings();
    bool finishDeviceChange(bool accepted);
    double tuningLimitRate() const { return sampleRatePending() ? kMaxSourceSampleRate : sampleRate(); }
    void fitTuningToRate(double rate);
    void clampViewToSource(double sourceRate);
    void setViewport(double storedZoom, double requestedOffset);
    void ensureTuneVisible();
    QVariantList audioOutputs_;
    bool audioRefreshing_=false,deviceRefreshing_=false;
    std::uint64_t deviceRequest_=0;
    QString notchEditToken() const;
    std::uint64_t notchRevision_ = 0;
    int selectedVfo_ = 0;
    bool applyActivePreset(double frequency, const std::string& mode, double bandwidth);
    bool changeCenter(double hz, std::optional<double> target, const DemodConfig& desired);
    bool tuneTo(double hz, const DemodConfig* preset=nullptr);
    DemodParams demodParamsFromConfig() const;
    bool prepareRecording();
    QString recordingFilePath(const QString& prefix, double frequency) const;
    AppConfig config_;
    IqProcessing playbackInputProcessing_;
    quint64 bandRevision_=0;
    BandPlan bandPlan_;
    std::shared_ptr<std::atomic<BandPlan::WriteState>> bandWrite_;
    QStringList workspaceNames_;
    void refreshWorkspaceNames();
    std::shared_ptr<std::atomic_bool> workspaceScan_;
    BroadcastSchedule broadcasts_;
    NearbyStations* nearby_ = nullptr;
    QString scheduleStatus_,overview_;
    bool fetchingSchedule_=false;
    bool catalogBusy_=false;
    QVariantMap targetDetails_;
    quint64 detailRequest_=0, orbitRequest_=0;
    QVariantList downlinks_;
    QString catalogStatus_;
    QTimer broadcastClock_;
    void pollDual();
    std::shared_ptr<CoherentCapture> dual_;
    QString dualPath_,dualMessage_;
    QElapsedTimer dualTimer_;
    bool dualSaving_=false;
    std::uint64_t dualRevision_=0;
    std::shared_ptr<IqTrigger> trigger_;
    std::shared_ptr<const TriggerClip> triggerClip_;
    std::shared_ptr<std::atomic_bool> triggerCancel_;
    QString triggerResult_;
    std::shared_ptr<BurstCapture> burstWorker_;
    BurstCapture::Status lastBurst_;
    bool burstArmed_=false;
    double burstCenter_=0;
    QNetworkReply* trunkEvents_ = nullptr;
    QElapsedTimer trunkEventClock_;
    std::unique_ptr<RigControl> trunkRig_;
    std::shared_ptr<radio::NativeChannel> trunkModule_;
    std::unique_ptr<ReceiverEngine> voiceEngine_;
    bool voiceExternal_=false;
    double trunkHome_=0;
    int trunkControl_=-1,trunkVoice_=-1,trunkGroup_=0; uint64_t lastGrant_=0,voiceFrames_=0,missedGrants_=0;
    double voiceHz_=0,trunkCenter_=0; QString trunkStatus_; QElapsedTimer grantAge_;
    QFutureWatcher<QString> bankJob_; std::shared_ptr<std::atomic_bool> bankCancel_; QString bankStatus_;
    std::shared_ptr<std::atomic_bool> overviewCancel_;
    UiStatus bandPlanStatus_{"使用内置常用频段参考"};
    QString configDirectory_, logDirectory_, configPath_, logPath_;
    PluginManager pluginManager_;
    bool pluginScanBusy_=false;
    std::shared_ptr<ReceiverBroadcast> feeds_ = std::make_shared<ReceiverBroadcast>();
    UdpMonitor udpMonitor_;
    AudioAnalyzerModel* audioAnalyzer_ = nullptr;
    SpectrumMonitor* spectrumMonitor_ = nullptr;
    const std::uint64_t receiverId_=newReceiverId();
    std::unique_ptr<ReceiverEngine> engine_;
    QPointer<SpectrumItem> spectrumItem_;
    QPointer<QObject> workbenchWindow_;
    QTimer statsTimer_, saveTimer_, diagnosticsTimer_, spectrumTimer_, scanTimer_;
    QTimer probeTimer_, retryTimer_;
    bool reconnectWanted_=false;
    int retryDelay_=1000;
    ProbeTap displayTap_ = ProbeTap::Off;
    bool integrate_ = false;
    int probeVfo_ = -1, loggerVfo_ = 0;
    std::string probeMode_;
    double probeFrequency_ = 0, probeBandwidth_ = 0;
    std::uint64_t probeGeneration_ = 0;
    ProbeTransform probeFft_{ChannelProbe::fftSize}, fineFft_{ChannelProbe::fineSize};
    QVariantMap probeFrame_;
    ProbeReading sliceLatest_,sliceFrozen_;
    ZoomSettings zoomSettings_;
    ZoomSpectrum zoomSpectrum_;
    ZoomTrace zoomTrace_;
    ProbeReading zoomReading_;
    VectorSettings vectorSettings_;
    VectorResult vectorResult_;
    OfdmSettings ofdmSettings_{.scf={128,4}};
    OfdmResult ofdmResult_;
    std::shared_ptr<const ProbeReading> instrumentReading_;
    bool instrumentPending_=false;
    bool ofdmBusy_=false;
    bool vectorBusy_=false, instrumentHold_=false;
    std::uint64_t instrumentRevision_=0;
    struct PowerBlock { double energy, count; };
    std::deque<PowerBlock> integration_;
    double integratedEnergy_ = 0, integratedCount_ = 0;
    std::optional<double> referenceDb_;
    QFile snrFile_;
    QElapsedTimer snrClock_;
    qint64 nextSnrMs_ = 0;
    quint64 snrRows_ = 0;
    QVariantList snrHistory_;
    EngineStats lastStats_;
    bool replayEnabled_=false;
    QString replayFile_;
    std::shared_ptr<std::atomic_bool> replayCancel_;
    std::vector<SoapyDeviceInfo> devices_;
    SoapyCapabilities deviceCapabilities_;
    SoapyFrontendSettings deviceFrontend_;
    int deviceIndex_ = -1;
    double requestedCenterHz_=0,requestedGainDb_=0,requestedPpm_=0;
    UiStatus deviceStatus_{"尚未搜索设备"};
    QString remoteAddress_;
    QVariantList frontendInputs_;
    AorIqCapabilities aorCapabilities_;
    QString frontendDetail_;
    bool enableAudio_ = true;
    bool inspectOnly_ = false;
    bool running_ = false, audioOk_ = false, diagnosticsActive_ = false;
    bool waterfallPaused_ = false, scanning_ = false;
    int scanIndex_ = -1;
    bool scanClassified_ = false;
    std::string scanBaseMode_;
    double scanBaseWidth_ = 0;
    std::shared_ptr<const SpectrumFrame> scanFrame_;
    qint64 scanFrameAt_ = 0;
    float scanNoiseDb_ = -200;
    bool quietScanChannel(double hz, double width) const;
    std::uint64_t scanReading_ = 0, scanUndecided_ = 0;
    double scanUndecidedHz_ = 0;
    UiStatus scanStatus_{"选择收藏或频段后启动扫描"};
    ScanPolicy scanPolicy_;
    QElapsedTimer scanClock_;
    QVariantList powerHistory_;
    int historyVfo_=-1, historyMode_=-1;
    double historyHz_=0, historyBandwidth_=0;
    quint64 historySamples_=0;
    QElapsedTimer historyClock_;
    double signalDbfs_ = -120.0;
    QString statsText_, diagnosticsText_, logText_, pluginSummary_, sourceOpenError_, recordingStatus_;
    std::string configWarning_;
    std::optional<double> sigmfRecordedCenter_;
    QTimer iqScheduleTimer_, iqLimitTimer_, dailyTimer_;
    struct DailyRun { bool wasRunning, tuned=false, recording=false; double center,offset,view; quint64 generation, baseline=0; QElapsedTimer age; double targetHz=0; qint64 deadlineMs=0; bool once=false; std::string id; };
    std::optional<DailyRun> daily_;
    std::unique_ptr<CatSerial> cat_;
    QStringList catPorts_;
    QString catStatus_;
    std::unique_ptr<RigControl> rig_, sharpRig_;
    QProcess sharpPanel_;
    QString sharpStatus_;
    std::unique_ptr<radio::Rotator> rotator_;
    friend class GeoService;
    friend class McpServer;
    McpServer* mcp_=nullptr;
    GeoService* geo_=nullptr;
    radio::AprsNetwork* aprsNetwork_ = nullptr;
    ShuttleDial* shuttle_ = nullptr;
    StationInstruments* instruments_ = nullptr;
    std::vector<radio::TxChannel> txChannels_;
    QFutureWatcher<QString> txJob_;
    std::shared_ptr<std::atomic_bool> cwKey_=std::make_shared<std::atomic_bool>(false);
    bool eventFilter(QObject* watched,QEvent* event) override;
    std::atomic<bool> txCancel_{false};
    enum class Ptt { Idle, Armed, Starting, Keyed, Stopping };
    Ptt ptt_ = Ptt::Idle;
    struct RemotePttGrant;
    std::shared_ptr<RemotePttGrant> remotePtt_;
    std::chrono::steady_clock::time_point remotePttDeadline_;
    QTimer remotePttTimer_;
    bool checkRemotePtt(bool lockInputs);
    friend struct ControllerTestAccess;
    SerialPort paddlePort_;
    QTimer paddleTimer_;
    QString paddleName_;
    std::shared_ptr<std::atomic_uint> paddleContacts_=std::make_shared<std::atomic_uint>(0);
    quint64 txGeneration_ = 0;
    bool txBusy_ = false;
    bool beginTransmitter(const QString& output, const QVariantMap& options,
                          std::shared_ptr<RemotePttGrant> grant = {});
    QString txStatus_, pendingTxFile_, lastTxFile_;
    int effectRoute_ = -1;
    bool lastEffectBypass_=false;
    std::array<std::shared_ptr<VstEffect>, kMaxVfos + 1> audioEffects_;
    std::array<QString, kMaxVfos + 1> effectPaths_;
    void clearChannelEffect(int id);
    QFutureWatcher<QVariantMap> trialJob_;
    std::atomic<bool> trialCancel_{false};
    QVariantMap trialState_;
    QTimer passTimer_;
    struct TrackedPass {
        QString tle;
        double lat, lon, nominal;
        int vfo;
        std::optional<Bookmark> preset;
        radio::PassTuning tuning;
    };
    std::optional<TrackedPass> pass_;
    QString passStatus_;
    void updatePassTracking();
    void endPassTracking(const QString& status);
    void initializeWorkbench();
    void pollAfc();
    void pollRdsAf();
    RdsAfFollower rdsAf_;
    QElapsedTimer afClock_;
    int pendingIqLimit_ = 0;
    SpectrumFrameCoalescer frameCoalescer_;
    std::atomic<std::shared_ptr<SpectrumDensity>> density_;
    std::atomic<bool> shuttingDown_{false};
    std::uint64_t engineGeneration_ = 0;
    QString lastReportedEngineError_;
};
} // namespace sdrx
