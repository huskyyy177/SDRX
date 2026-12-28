#include "app/UiText.h"
#include <set>
#include "app/AppController.h"
#include "app/GeoService.h"
#include "app/McpServer.h"
#include "app/AudioAnalyzerModel.h"
#include "app/SpectrumMonitor.h"
#include <QTimeZone>
#include "app/RigControl.h"
#include "radio/Rotator.h"
#include "app/CatSerial.h"
#include "app/AppControllerUtils.h"
#include "log/Log.h"
#include "audio/VstEffect.h"
#include "ui/SpectrumItem.h"
#include "dsp/LiquidDsp.h"
#include <QClipboard>
#include <QtConcurrentRun>
#include <QCoreApplication>
#include <QDateTime>
#include "core/RtlTcpSource.h"
#include "core/SourceCatalog.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>

namespace sdrx {
using namespace controller_detail;

namespace {
const char* const modeNames[] = {"NFM", "AM", "WFM", "USB", "LSB", "CW", "DSB", "RAW"};
const double modeBandwidths[] = {12500.0, 10000.0, 150000.0, 2700.0, 2700.0, 500.0, 6000.0, 48000.0};
const char* const demoNames[] = {"nfm", "am", "wfm", "usb", "lsb", "cw", "multisignal"};
QString levelTag(int level) {
    const char* tags[] = {"TRC", "DBG", "INF", "WRN", "ERR", "CRT", "OFF"};
    return QString::fromLatin1(tags[std::clamp(level, 0, 6)]);
}
}
QObject* AppController::audioAnalyzer() const { return audioAnalyzer_; }
QObject* AppController::spectrumMonitor() const { return spectrumMonitor_; }

AppController::AppController(QString configDirectory, QString logDirectory, QObject* parent, bool enableAudio, bool inspectOnly)
    : QObject(parent), configDirectory_(std::move(configDirectory)), logDirectory_(std::move(logDirectory)),
      enableAudio_(enableAudio), inspectOnly_(inspectOnly) {
    audioAnalyzer_ = new AudioAnalyzerModel(this);
    spectrumMonitor_ = new SpectrumMonitor(configDirectory_,this);
    connect(this,&AppController::runningChanged,this,[this]{if (!running_) spectrumMonitor_->stop();});
    connect(this, &AppController::runningChanged, this, [this] { audioAnalyzer_->setRunning(running_); });
    configPath_ = QDir(configDirectory_).filePath(QStringLiteral("config.toml"));
    logPath_ = qstr(Log::logFilePath());
    loadConfig();
    connect(this,&AppController::bandPlanChanged,this,[this]{++bandRevision_;});
    nearby_ = new NearbyStations(configDirectory_, this);
    connect(nearby_, &NearbyStations::labelsChanged, this, &AppController::bandPlanChanged);
    initSchedules();
    refreshWorkspaceNames();
    connect(&bankJob_,&QFutureWatcher<QString>::finished,this,[this]{bankStatus_=bankJob_.result(); emit statsChanged();});
    const QString bandPath = QDir(configDirectory_).filePath("bandplan.json");
    if (QFileInfo::exists(bandPath)) {
        QString error;
        if (!bandPlan_.loadFile(bandPath, &error)) {
            bandPlanStatus_ = {"频段表读取失败，使用内置参考（%1）", {error}};
        } else if (!bandPlan_.empty()) {
            bandPlanStatus_ = {"已加载 %1 个自定义频段", {QString::number(bandPlan_.entries().size())}};
        }
    }
    for (auto signal : {&AppController::sourceChanged, &AppController::devicesChanged, &AppController::tuningChanged,
                        &AppController::demodChanged, &AppController::audioChanged, &AppController::displayChanged})
        connect(this, signal, this, &AppController::settingsChanged);
    config_.display.split_fraction = std::clamp(config_.display.split_fraction,kMinSplitFraction,kMaxSplitFraction);
    if (config_.source.wav_path.empty())
        config_.source.wav_path = QDir(QCoreApplication::applicationDirPath()).filePath("demo/demo_nfm_240k.wav").toStdString();
    if (config_.recording_directory.empty())
        config_.recording_directory = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SDRX Recordings").toStdString();
    if (config_.demo_index == 0) {
        for (int i = 0; i < 7; ++i) if (config_.source.demo_mode == demoNames[i]) config_.demo_index = i;
    }
    probeTimer_.setInterval(100);
    probeTimer_.setTimerType(Qt::PreciseTimer);
    connect(&probeTimer_, &QTimer::timeout, this, &AppController::pollProbes);
    connect(this,&AppController::settingsChanged,this,&AppController::powerCalibrationChanged);
    connect(this, &AppController::settingsChanged, this, &AppController::updateProbeRouting);
    connect(this, &AppController::runningChanged, this, &AppController::updateProbeRouting);
    // Invalidate immediately even when a setting changes and is restored between meter ticks.
    connect(this, &AppController::settingsChanged, this, [this] {
        if (powerMeasurement_ && !powerConditionsMatch()) cancelPowerMeasurement();
    });
    retryTimer_.setSingleShot(true);
    connect(&retryTimer_,&QTimer::timeout,this,[this] { if (reconnectWanted_) start(); });
    if (!inspectOnly_) initializeRecordingTimers();
    initializeCat();
    initializeWorkbench();
    geo_=new GeoService(*this,configDirectory_);
    mcp_=new McpServer(*this);
    if (inspectOnly_) return;
    loadPlugins(); createEngine();
    if (sourceIndex() == 6 || sourceIndex() == 8 || sourceIndex() == 9) refreshFrontend();
    statsTimer_.setInterval(200);
    connect(&statsTimer_, &QTimer::timeout, this, &AppController::refreshStats); statsTimer_.start();
    saveTimer_.setSingleShot(true); saveTimer_.setInterval(700);
    connect(&saveTimer_, &QTimer::timeout, this, &AppController::saveNow);
    diagnosticsTimer_.setInterval(1000);
    connect(&diagnosticsTimer_, &QTimer::timeout, this, [this] {
        if (diagnosticsActive_ || logText_.isEmpty()) refreshDiagnostics();
    }); diagnosticsTimer_.start();
    spectrumTimer_.setSingleShot(true); spectrumTimer_.setInterval(80);
    connect(&spectrumTimer_, &QTimer::timeout, this, &AppController::applySpectrumConfig);
    scanClock_.start();
    scanTimer_.setTimerType(Qt::PreciseTimer);
    scanTimer_.setInterval(20); connect(&scanTimer_, &QTimer::timeout, this, &AppController::scanNext);
    refreshDiagnostics();
    spdlog::info("SDRX {} initialized; config={}", version().toStdString(), configPath_.toStdString());
}
QObject* AppController::geo() const { return geo_; }
QObject* AppController::mcp() const { return mcp_; }
AppController::~AppController() {
    delete mcp_; mcp_=nullptr;
    delete geo_; geo_=nullptr;
    cancelTriggerExport();
    if (workspaceScan_) *workspaceScan_=true;
    if (bandWrite_) {
        auto expected=BandPlan::WriteState::Preparing;
        bandWrite_->compare_exchange_strong(expected,BandPlan::WriteState::Cancelled);
    }
    shuttingDown_.store(true);
    if(bankCancel_) *bankCancel_=true; bankJob_.waitForFinished();
    txCancel_ = true; trialCancel_ = true;
    txJob_.waitForFinished(); trialJob_.waitForFinished();
    sharpPanel_.disconnect(this);
    if (sharpPanel_.state()!=QProcess::NotRunning) {
        sharpPanel_.terminate(); if (!sharpPanel_.waitForFinished(400)) {sharpPanel_.kill(); sharpPanel_.waitForFinished(500);}
    }
    sharpRig_.reset(); rig_.reset(); cat_.reset();
    statsTimer_.stop(); saveTimer_.stop(); diagnosticsTimer_.stop(); spectrumTimer_.stop(); scanTimer_.stop();
    destroyEngine();
    if (!inspectOnly_) saveConfig();
}
QString AppController::version() const {
    return QCoreApplication::applicationVersion();
}
QVariantMap AppController::rtlTcpSettings() const {
    const auto& tcp = config_.source.rtlTcp;
    return {{"host", qstr(tcp.host)}, {"port", tcp.port}, {"rate", tcp.sampleRate},
            {"gain", tcp.gainTenthsDb / 10.0}, {"ppm", tcp.ppm}, {"tunerAgc", tcp.tunerAgc}};
}
QString AppController::rtlTcpStatus() const {
    if (sourceIndex() != 3) return {};
    if (running_) return receiveReady() ? uiText("已接收 IQ") : uiText("正在等待 IQ 数据…");
    return lastStats_.error.empty() ? uiText("未连接") : uiText(lastStats_.error.c_str());
}
QString AppController::sourceName() const {
    if (engine_) {
        const auto info = engine_->sourceInfo();
        if (info.type == "wav") return uiText("WAV 回放 · ") + QFileInfo(wavPath()).fileName();
        if (info.type == "demo") return uiText("内置演示 · ") + demoModes().value(config_.demo_index);
        return uiText(info.name.c_str());
    }
    const auto* choice = findSourceChoice(config_.source.type);
    return choice ? uiText(choice->label) : uiText("未加载信号源");
}
QString AppController::wavPath() const { return qstr(config_.source.wav_path); }
double AppController::sampleRate() const {
    if (engine_) return engine_->source().streamSampleRate();
    return sourceIndex() == 3 ? config_.source.rtlTcp.sampleRate : requestedSampleRate();
}
QStringList AppController::demoModes() const { return {uiText("NFM · 多音调制"), uiText("AM · 幅度调制"), uiText("WFM · 宽带调频"), uiText("USB · 上边带"), uiText("LSB · 下边带"), uiText("CW · 莫尔斯电码"), uiText("多信号 · 强弱与邻道")}; }
QStringList AppController::demodModes() const {
    QStringList names{"NFM", "AM", "WFM", "USB", "LSB", "CW", "DSB", "RAW"};
    for (const auto& mode:pluginManager_.modes()) names<<QString::fromStdString(mode.id);
    return names;
}
int AppController::activeMode() const {
    return static_cast<int>(demodModes().indexOf(activeModeName()));
}
QString AppController::activeModeName() const {
    return qstr(activeVfo() ? config_.auxiliary(activeVfo()).mode : config_.demod.mode);
}
void AppController::setActiveVfo(int index) {
    if (!config_.hasVfo(index) || index == activeVfo()) return;
    if (scanning_) setScanning(false);
    if (pass_ && pass_->vfo != index) stopPassTracking();
    selectedVfo_ = index;
    ++notchRevision_;
    emit settingsChanged();
    emit signalChanged();
}
bool AppController::tuneActive(double hz) {
    if (!activeVfo()) return tuneTo(hz);
    if (!setSetting("vfo.frequency", hz)) return false;
    ensureTuneVisible();
    return true;
}
void AppController::setActiveFrequency(double hz) { tuneActive(hz); }
void AppController::tuneInWindow(double hz) {
    if (!std::isfinite(hz)) return;
    const auto& mode = activeVfo() ? config_.auxiliary(activeVfo()).mode : config_.demod.mode;
    const auto [low, high] = tuningRange(sampleRate(), activeBandwidth(), mode);
    const double center = centerFrequency();
    const double first = std::max(1.0, center + low);
    const double last = std::min(9999999999.0, center + high);
    if (first > last) return;
    const double frequency = std::clamp(hz, first, last);
    if (std::abs(frequency - activeFrequency()) < 0.01) return;
    // Plot gestures operate inside the current IQ span, even when the source can retune.
    if (activeVfo()) setSetting("vfo.frequency", frequency);
    else setTunedOffset(frequency - center);
}
void AppController::resizeActivePassband(double hz) {
    if (!std::isfinite(hz)) return;
    const auto& mode = activeVfo() ? config_.auxiliary(activeVfo()).mode : config_.demod.mode;
    const double offset = activeFrequency() - centerFrequency();
    const double edge = sampleRate() * 0.5 - 1.0;
    double fit = 2.0 * (edge - std::abs(offset));
    if (mode == "USB") fit = edge - offset;
    if (mode == "LSB") fit = edge + offset;
    const double widthLimit = std::min(maxBandwidthHz(), fit);
    const double minimum = std::min(minimumBandwidth(mode), sampleRate() * 0.4);
    if (widthLimit < minimum) return;
    const double width = std::clamp(hz, minimum, widthLimit);
    if (std::abs(width - activeBandwidth()) >= 0.01) setActiveBandwidth(width);
}
void AppController::zoomAt(double factor, double fraction) {
    if (!std::isfinite(factor) || !std::isfinite(fraction)) return;
    const double rate = sampleRate();
    const double next = effectiveSpectrumZoom(factor, rate);
    const double relative = std::clamp(fraction, 0.0, 1.0) - 0.5;
    const double offset = viewOffset() + relative * (rate / zoom() - rate / next);
    const double minimum = minimumSpectrumZoom(rate);
    // Log-slider endpoints can be one rounding step above the minimum. An explicit
    // 1x on a wide receiver still means IQ full width after switching sources.
    const bool overview = factor <= 0.0 || (minimum < 1.0 && (next == minimum || qFuzzyCompare(next, minimum)));
    setViewport(overview ? 0.0 : next, offset);
}
double AppController::modeDefaultBandwidth(int index) const {
    const int builtin=int(std::size(modeBandwidths));
    if (index>=0 && index<builtin) return modeBandwidths[index];
    const auto modes=pluginManager_.modes();
    return index>=builtin && index-builtin<int(modes.size()) ? modes[index-builtin].bandwidth : 12500.;
}
void AppController::setActiveMode(int index) {
    if (index < 0 || index >= demodModes().size() || index == activeMode()) return;
    if (activeVfo()) applyActivePreset(activeFrequency(), demodModes()[index].toStdString(), modeDefaultBandwidth(index));
    else setDemodIndex(index);
}
void AppController::setActiveBandwidth(double hz) {
    if (activeVfo()) setSetting("vfo.bandwidth_hz", hz);
    else setBandwidthHz(hz);
}
int AppController::demodIndex() const { return static_cast<int>(demodModes().indexOf(qstr(config_.demod.mode))); }
void AppController::refreshAudioOutputs() {
    if (audioRefreshing_) return;
    audioRefreshing_=true;
    if (audioOutputs_.isEmpty()) {
        audioOutputs_.append(QVariantMap{{"id",""},{"name",uiText("系统默认输出")}});
        emit audioOutputsChanged();
    }
    auto watcher=new QFutureWatcher<std::vector<AudioOutput::Device>>(this);
    connect(watcher,&QFutureWatcher<std::vector<AudioOutput::Device>>::finished,this,[this,watcher]{
        watcher->deleteLater();audioRefreshing_=false;
        QVariantList outputs{QVariantMap{{"id",""},{"name",uiText("系统默认输出")}}};
        for (const auto& endpoint:watcher->result())
            outputs.append(QVariantMap{{"id",qstr(endpoint.id)},{"name",qstr(endpoint.name)}});
        audioOutputs_=outputs;emit audioOutputsChanged();
    });
    watcher->setFuture(QtConcurrent::run([]{return AudioOutput::playbackDevices();}));
}
QString AppController::audioDevice() const { return qstr(lastStats_.audioDevice); }
QString AppController::audioError() const { return uiText(lastStats_.audioError.c_str()); }
QString AppController::secondaryStatus() const {
    if (!config_.secondary.enabled) return uiText("VFO B 已关闭");
    return QStringLiteral("VFO B · %1 · %2 · %3").arg(formatFrequency(config_.secondary.frequency), qstr(config_.secondary.mode),
        secondaryActive() ? QStringLiteral("%1 dBFS").arg(secondaryPowerDb(), 0, 'f', 1) : uiText("等待接收"));
}
QString AppController::rdsStatus() const {
    if (!config_.audio.rds_enabled) return uiText("RDS 实验解码未启用");
    if (config_.demod.mode!="WFM") return uiText("RDS 需要 WFM 模式");
    if (!running_) return uiText("RDS 等待接收");
    if (rdsAf_.probing()) return uiText("RDS 正在核对备频的 PI");
    if (!rdsSynced()) return uiText("RDS 正在寻找有效数据组");
    const auto& rds = lastStats_.rds;
    QStringList parts{uiText("RDS · PI %1 · 有效组 %2").arg(rds.pi,4,16,QChar('0')).arg(rds.goodGroups)};
    if (rds.ta) parts << (*rds.ta ? "TA ON" : "TA OFF");
    QStringList af;
    for (auto khz : rds.afKhz) af << QString::number(khz/1000.,'f',1);
    if (!af.empty()) parts << "AF " + af.join(", ") + " MHz";
    if (rds.clockUtc) parts << "CT " + QDateTime::fromSecsSinceEpoch(*rds.clockUtc, QTimeZone::UTC).toString(Qt::ISODate);
    for (const auto& [pi, net] : rds.networks)
        parts << QStringLiteral("EON %1 %2%3").arg(pi,4,16,QChar('0')).arg(qstr(net.ps), net.ta.value_or(false) ? " TA" : "");
    return parts.join(QStringLiteral(" · "));
}
QString AppController::signalSuggestion() const {
    const auto& estimate=lastStats_.channels[activeVfo()].classification;
    if (!running_ || !estimate.ready || estimate.kind==SignalKind::Unknown) return uiText("信号特征建议（实验）：信息不足");
    return uiText("疑似 %1 · 特征评分 %3/100 · 占用带宽 %2").arg(
        QString::fromLatin1(signalKindName(estimate.kind)),formatFrequency(estimate.occupiedBandwidthHz)).arg(qRound(estimate.confidence * 100));
}
bool AppController::freeTuning() const {
    if (sourceIndex() == 0) return config_.source.demo_free_tuning;
    if (sourceIndex() == 4 && running_) return frontendStatus().value("canTune").toBool();
    return sourceIndex() >= 2 && sourceIndex() != 6;
}
void AppController::setFreeTuning(bool value) {
    if (sourceIndex() != 0 || config_.source.demo_free_tuning == value) return;
    config_.source.demo_free_tuning = value; emit tuningChanged(); scheduleSave();
}
void AppController::loadConfig() {
    std::string warning; config_ = AppConfig::load(fsPath(configPath_), &warning);
    configWarning_ = warning; if (!warning.empty()) spdlog::warn("{}", warning);
}
void AppController::loadPlugins() {
    pluginManager_.scanIsolated(fsPath(QDir(QCoreApplication::applicationDirPath()).filePath("plugins")),config_.disabledPlugins);
    pluginSummary_ = uiText(pluginManager_.summary().c_str());
}
void AppController::destroyEngine() {
    if(geo_) geo_->receiverClosing();
    spectrumMonitor_->stop();
    cancelDual();
    stopTrigger();
    rdsAf_ = {};
    if (ptt_ != Ptt::Idle) { releasePtt(); txJob_.waitForFinished(); }
    cancelDailyForSourceChange();
    clearTrunk();
    if(bankCancel_) *bankCancel_=true;
    clearBursts();
    if (overviewCancel_) *overviewCancel_=true;
    if (!overview_.isEmpty()) { overview_.clear(); emit overviewChanged(); }
    retryTimer_.stop(); reconnectWanted_=false; retryDelay_=1000;
    cancelReplayExport(); replayEnabled_=false;
    if (pass_) stopPassTracking();
    probeTimer_.stop();
    stopSnrLog();
    clearProbeReading();
    ++engineGeneration_;
    density_.store({});
    audioAnalyzer_->setRunning(false);
    if (engine_) { engine_->stop(); if(geo_) geo_->collect(); engine_.reset(); }
    frameCoalescer_.reset();
    if (spectrumItem_) spectrumItem_->clearHistory();
    running_ = false; lastStats_ = {}; lastStats_.receiverId=receiverId_; powerHistory_.clear(); historySamples_=0;
    iqLimitTimer_.stop();
}
void AppController::createEngine() {
    destroyEngine(); lastReportedEngineError_.clear();
    playbackInputProcessing_ = {};
    sourceOpenError_.clear();
    sigmfRecordedCenter_.reset();
    ++notchRevision_;
    deviceCapabilities_ = {};
    deviceFrontend_ = {};
    try {
        std::unique_ptr<ISampleSource> source;
        std::optional<double> recordedCenter;
        if (sourceIndex() == 1) {
            source = createFileSource(true, &recordedCenter);
        } else if (sourceIndex() == 3) {
            source = std::make_unique<RtlTcpSource>(config_.source.rtlTcp, centerFrequency());
            config_.source.center_frequency = source->info().centerFrequency;
        } else if (sourceIndex() >= 4) {
            source = createFrontendSource();
        } else if (sourceIndex() == 2) {
            if (config_.source.device_args.empty()) {
                if (deviceStatus_.key.isEmpty()) deviceStatus_ = "请刷新并选择设备";
                emit devicesChanged(); emit sourceChanged(); emit tuningChanged(); emit runningChanged(); emit recordingChanged();
                return;
            }
            const auto openHardware = [&] {
                SoapySourceSettings settings;
                settings.deviceArgs = config_.source.device_args; settings.sampleRate = requestedSampleRate();
                settings.frontend = config_.source.frontend;
                settings.bitpack = config_.source.bitpack;
                if (config_.source.type == "airspy") settings.airspy = config_.source.airspy;
                settings.decimation = config_.source.decimation;
                settings.centerFrequency = centerFrequency(); settings.gain = deviceGain();
                settings.frequencyCorrection = devicePpm(); settings.automaticGain = hardwareAgc();
                requestedCenterHz_=settings.centerFrequency;
                requestedGainDb_=settings.gain;
                requestedPpm_=settings.frequencyCorrection;
                settings.directSampling = config_.source.direct_sampling; settings.rtlAgc = config_.source.rtl_agc;
                settings.offsetTuning = config_.source.offset_tuning; settings.biasTee = config_.source.bias_tee;
                settings.frequencyShift = config_.source.frequency_shift_enabled ? config_.source.frequency_shift_hz : 0.0;
                return std::make_unique<SoapySource>(std::move(settings), &config_.source.rxBuffers);
            };
            auto hardware = openHardware();
            deviceCapabilities_ = hardware->capabilities();
            if (!hardware->isOpen() && deviceCapabilities_.known) {
                const double previousRate = requestedSampleRate();
                const double previousCenter = centerFrequency();
                fitDeviceTuning();
                if (requestedSampleRate() != previousRate || centerFrequency() != previousCenter) {
                    hardware.reset();
                    hardware = openHardware();
                    deviceCapabilities_ = hardware->capabilities();
                }
            }
            if (!hardware->isOpen()) throw std::runtime_error(hardware->error());
            config_.source.soapy_sample_rate = requestedSampleRate();
            deviceFrontend_ = hardware->settings().frontend;
            config_.source.device_gain = hardware->settings().gain;
            config_.source.device_ppm = hardware->settings().frequencyCorrection;
            config_.source.hardware_agc = hardware->settings().automaticGain;
            config_.source.direct_sampling = hardware->settings().directSampling;
            config_.source.rtl_agc = hardware->settings().rtlAgc;
            config_.source.offset_tuning = hardware->settings().offsetTuning;
            config_.source.bias_tee = hardware->settings().biasTee;
            source = std::move(hardware);
            deviceStatus_ = {"设备已打开 · %1", {qstr(source->info().name)}};
            config_.source.center_frequency = source->info().centerFrequency; emit devicesChanged();
        } else {
            const DemoMode scenes[] = {DemoMode::NfmTone, DemoMode::AmTone, DemoMode::WfmTone, DemoMode::UsbTone, DemoMode::LsbTone, DemoMode::CwTone, DemoMode::MultiSignal};
            config_.source.sample_rate = std::max(config_.source.sample_rate, config_.demo_index == 2 ? 480000.0 : 240000.0);
            source = std::make_unique<DemoSource>(scenes[std::clamp(config_.demo_index, 0, 6)], config_.source.sample_rate, true);
        }
        if (sourceIndex() < 2) source->setCenterFrequency(centerFrequency());
        const double actualRate = source->info().sampleRate;
        // Keep the requested hardware rate for the next open. Drivers may
        // quantize their readback to a value absent from their discrete list.
        if (sourceIndex() < 2) config_.source.sample_rate = actualRate;
        if (!config_.source.streamDeterminesRate()) fitTuningToRate(actualRate);
        const auto spectrum = spectrumConfig();
        engine_ = std::make_unique<ReceiverEngine>(std::move(source), spectrum, demodParamsFromConfig(), &pluginManager_, receiverId_);
        engine_->setBroadcast(feeds_);
        engine_->setAudioAnalysis(audioAnalyzer_->stream(), audioAnalyzer_->captureStream());
        for (int id = -1; id < kMaxVfos; ++id) engine_->setAudioEffect(audioEffects_[id + 1], id);
        engine_->setAudioDevice(config_.audio.output_id);
        for (int id=0;id<kMaxVfos;++id) engine_->setVfoOutput(id,config_.audio.vfoOutputs[id]);
        restoreBandGain();
        engine_->setAudioLatency(config_.audio.latency_ms);
        engine_->setMonitorBalance(config_.audio.pan);
        engine_->setPrimaryMix(config_.audio.primary_mix, config_.audio.primary_pan);
        engine_->setMonitorRoute(audioRoute(config_.audio.monitor_route));
        const auto processing = inputProcessing();
        engine_->setInputCorrection(processing.correction, processing.invertSpectrum, processing.removeDc);
        engine_->setPluginsEnabled(config_.audio.plugins_enabled);
        applyRecordingOptions();
        applySecondaryParams();
        const auto generation = engineGeneration_;
        engine_->setFrameCallback([this, generation](SpectrumFrameLease frame) { postFrame(std::move(frame), generation); });
        applyDisplaySettings(); if (spectrumItem_) spectrumItem_->clearHistory();
        if (sourceIndex()==1) {
            sigmfRecordedCenter_ = recordedCenter;
            launchOverview();
        }
    } catch (const std::exception& exception) {
        const QString message = uiText("信号源打开失败：%1").arg(uiSourceError(exception.what()));
        sourceOpenError_ = message;
        engine_.reset();
        if (sourceIndex() == 2) { deviceStatus_ = {"信号源打开失败：%1", {uiSourceError(exception.what())}}; emit devicesChanged(); }
        spdlog::error("{}", message.toStdString()); emit errorOccurred(message);
    }
    emit sourceChanged(); emit devicesChanged(); emit tuningChanged(); emit demodChanged(); emit displayChanged(); emit runningChanged(); emit recordingChanged();
}
DemodParams AppController::demodParamsFromConfig() const {
    DemodParams p;
    p.ifSettings = config_.ifSettings[0]; p.tunedHz = tunedFrequency();
    p.pluginMode = config_.demod.mode.starts_with("X-") ? config_.demod.mode : "";
    p.mode = demodModeFromString(config_.demod.mode); p.offsetHz = tunedOffset(); p.bandwidthHz = bandwidthHz();
    p.volume = muted() ? 0.0 : (config_.audio.unity_gain ? 1.0 : volume()); p.squelchDb = config_.audio.squelch_db;
    p.snrSquelch = config_.audio.snr_squelch; p.snrThresholdDb = config_.audio.snr_threshold_db; p.deemphasis = deemphasis();
    p.squelchEnabled = config_.audio.squelch_enabled; p.cwShiftHz = config_.demod.cw_shift_hz;
    p.multipath = config_.demod.multipath;
    p.antiFading = config_.demod.anti_fading; p.lockCarrier = config_.demod.lock_carrier; p.stickyLock = config_.demod.sticky_lock;
    p.wfmStereo = config_.audio.wfm_stereo; p.deemphasisUs = config_.audio.deemphasis_us;
    p.noiseBlanker = config_.audio.noise_blanker; p.noiseBlankerThreshold = config_.audio.noise_blanker_threshold;
    p.noiseReduction = config_.audio.noise_reduction; p.noiseReductionStrength = config_.audio.noise_reduction_strength;
    p.notchEnabled = config_.audio.notch_enabled; p.notchHz = config_.audio.notch_hz; p.notchWidthHz = config_.audio.notch_width_hz;
    const auto& audio = config_.audio;
    p.noiseBlankerPulseUs = audio.noise_blanker_pulse_us;
    p.noiseBlankerWindowMs = audio.noise_blanker_window_ms;
    p.audioBlanker = audio.audio_blanker;
    p.audioBlankerThresholdDb = audio.audio_blanker_threshold_db;
    p.audioBlankerPulseUs = audio.audio_blanker_pulse_us;
    p.audioBlankerWindowMs = audio.audio_blanker_window_ms;
    p.audioFilter = audio.output_filter;
    if (audio.filter_custom) {
        p.audioHighpassHz = audio.filter_highpass_hz;
        p.audioLowpassHz = audio.filter_lowpass_hz;
    }
    p.agc = audio.agc_enabled;
    p.agcThresholdDb = audio.agc_threshold_db;
    p.agcDecayMs = audio.agc_decay_ms;
    p.agcHang = audio.agc_hang;
    p.subtone=Subtone::parse(config_.audio.subtone).value_or(Subtone{});
    p.rdsEnabled = audio.rds_enabled;
    return p;
}
void AppController::applyDemodParams() { if (engine_) { engine_->setDemodParams(demodParamsFromConfig()); applySecondaryParams(); } }
bool AppController::applySecondaryParams(bool reportError) {
    bool ok = applyChannel(1, reportError);
    for (const auto& [id, c] : config_.extraVfos) ok = applyChannel(id, reportError) && ok;
    return ok;
}
void AppController::updateAudioRoutesAfterRemoval() {
    if (engine_ && !config_.canRecordRoute(config_.recording.audio_route)) engine_->stopAudioRecording();
    config_.normalizeAudioRoutes();
    if (engine_) for (int id=1;id<kMaxVfos;++id) if (!config_.hasVfo(id)) engine_->setVfoOutput(id,{});
    if (engine_) engine_->setMonitorRoute(audioRoute(config_.audio.monitor_route));
}
bool AppController::applyChannel(int id, bool reportError, bool deferRoutes) {
    auto& c = config_.auxiliary(id);
    if (!c.enabled) {
        if (selectedVfo_ == id) selectedVfo_ = 0;
        if (engine_) engine_->enableChannel(id, false);
        return true;
    }
    if (sampleRatePending()) return true;
    if (!engine_) {
        if (reportError) emit errorOccurred(uiText("请先选择有效信号源"));
        return false;
    }
    c.bandwidth_hz = std::clamp(c.bandwidth_hz, std::min(minimumBandwidth(c.mode), sampleRate()*.4), maxBandwidthHz());
    auto p = demodParamsFromConfig();
    p.subtone=Subtone::parse(c.subtone).value_or(Subtone{});
    p.ifSettings = config_.ifSettings[id]; p.tunedHz = c.frequency;
    p.pluginMode = c.mode.starts_with("X-") ? c.mode : "";
    p.mode = demodModeFromString(c.mode); p.offsetHz = c.frequency - centerFrequency();
    p.bandwidthHz = c.bandwidth_hz; p.volume = c.volume;
    p.squelchEnabled = c.squelch_enabled; p.squelchDb = c.squelch_db;
    p.snrSquelch = c.snr_squelch; p.snrThresholdDb = c.snr_threshold_db;
    const auto [low, high] = tuningRange(sampleRate(), p.bandwidthHz, c.mode);
    if (p.offsetHz < low || p.offsetHz > high) {
        if (reportError) emit errorOccurred(uiText("VFO %1 的整个通带须位于当前采样窗口内").arg(qstr(vfoName(id))));
        else {
            engine_->enableChannel(id, false, daily_.has_value());
            // A temporary scheduled retune must not delete the operator's routes.
            if (id == 1 && !daily_) {
                c.enabled = false;
                ++notchRevision_;
                std::erase_if(config_.analysisInputs, [id](const auto& route) { return route.first == id || route.second == id; });
                if (selectedVfo_ == 1) selectedVfo_ = 0;
                if (!deferRoutes) updateAudioRoutesAfterRemoval();
            }
        }
        return false;
    }
    if (!engine_->setChannelParams(id, p, c.pan)) {
        if (reportError) emit errorOccurred(uiText(engine_->lastError().c_str()));
        return false;
    }
    engine_->enableChannel(id, true);
    return true;
}
QVariantList AppController::vfos() const {
    QVariantList rows;
    const int last = config_.extraVfos.empty() ? 1 : config_.extraVfos.rbegin()->first;
    for (int id = 0; id <= last; ++id) {
        QVariantMap row{{"id", id}, {"name", qstr(vfoName(id))}, {"present", config_.hasVfo(id)}};
        if (id == 0) { row.insert("volume", config_.audio.primary_mix); row.insert("pan", config_.audio.primary_pan);
            row.insert("frequency", tunedFrequency()); row.insert("bandwidth", bandwidthHz()); row.insert("mode", qstr(config_.demod.mode)); }
        else if (id == 1 || config_.hasVfo(id)) {
            const auto& c = config_.auxiliary(id);
            row.insert("frequency", c.frequency); row.insert("bandwidth", c.bandwidth_hz); row.insert("mode", qstr(c.mode));
            row.insert("volume", c.volume); row.insert("pan", c.pan);
        }
        rows.push_back(row);
    }
    return rows;
}
QVariantMap AppController::activeMeter() const {
    const auto& m = lastStats_.channels[activeVfo()];
    return {{"power", m.powerDb}, {"referenceDb", m.referenceDb}, {"open", running_ && m.receiving && m.open}, {"snr", m.snrDb},
            {"receiving", running_ && m.receiving},
            {"decoded", running_ && m.receiving && config_.audio.plugins_enabled ? qstr(pluginManager_.decoderText(activeVfo())) : QString{}}};
}
int AppController::addVfo() {
    for (int id = 1; id < kMaxVfos; ++id) if (!config_.hasVfo(id) && id!=trunkVoice_) {
        if (id == 1) {
            if (!setSetting("secondary.enabled", true)) return -1;
        } else {
            auto& c = config_.extraVfos[id];
            c.enabled = true; c.frequency = activeFrequency();
            c.mode = demodModes().value(activeMode()).toStdString(); c.bandwidth_hz = activeBandwidth();
            const auto [low, high] = tuningRange(tuningLimitRate(), c.bandwidth_hz, c.mode);
            c.frequency = std::clamp(c.frequency, centerFrequency()+low, centerFrequency()+high);
            if (!applyChannel(id, true)) { config_.extraVfos.erase(id); return -1; }
        }
        setActiveVfo(id); scheduleSave(); return id;
    }
    emit errorOccurred(uiText("最多可同时配置 %1 个接收通道").arg(kMaxVfos)); return -1;
}
bool AppController::removeVfo(int id) {
    if (id <= 0 || !config_.hasVfo(id)) return false;
    if (id == 1) return setSetting("secondary.enabled", false);
    if (engine_) engine_->removeChannel(id);
    clearChannelEffect(id);
    ++notchRevision_;
    config_.extraVfos.erase(id); config_.ifSettings[id] = {};
    std::erase_if(config_.analysisInputs, [id](const auto& route) { return route.first == id || route.second == id; });
    if (selectedVfo_ == id) selectedVfo_ = 0;
    updateAudioRoutesAfterRemoval();
    emit settingsChanged(); refreshStats(); scheduleSave(); return true;
}
bool AppController::applySecondaryFrequency(const QString& text) {
    double hz = 0.0;
    if (!parseFrequency(text, &hz)) { emit errorOccurred(uiText("VFO B 频率格式无效，可输入 100.05 MHz")); return false; }
    return setSetting("secondary.frequency", hz);
}
QVariantList AppController::visibleBandLabels(double left,double right,int budget) const {
    if (!std::isfinite(right-left) || !(right>left) || budget<=0) return {};
    budget=std::min(200,budget);
    auto labels=bandPlan_.visible(left,right,budget);
    if (labels.size()>=budget) return labels;
    std::set<std::pair<double,double>> seen;
    for (const auto& item:labels) {
        const auto band=item.toMap();seen.emplace(band["start"].toDouble(),band["end"].toDouble());
    }
    auto add=[&](const QVariantList& rows,bool translate=false) {
        for (const auto& item:rows) {
            if (labels.size()>=budget) break;
            auto band=item.toMap();
            const double lo=band["start"].toDouble(),hi=band["end"].toDouble();
            if (lo>=right || (band["marker"].toBool() ? hi<left : hi<=left) || !seen.emplace(lo,hi).second) continue;
            if (translate) band["name"]=QCoreApplication::translate("SDRX",band["name"].toString().toUtf8().constData());
            labels.append(band);
        }
    };
    if (nearby_) add(nearby_->labels(left,right));
    if (labels.size()<budget && broadcasts_.size()) add(broadcasts_.active(QDateTime::currentDateTimeUtc(),left,right));
    add(BandPlan::referenceLabels(),true);
    return labels;
}
QVariantList AppController::spectrumBandLabels() const {
    // Custom names and presets get the first label lanes. Keep the built-in
    // context outside them, omitting exact duplicates at the same interval.
    auto labels = bandPlan();
    const double middle = centerFrequency() + viewOffset(), half = sampleRate() / (2 * zoom());
    if (nearby_) labels.append(nearby_->labels(middle - half, middle + half));
    if (broadcasts_.size()) labels.append(broadcasts_.active(QDateTime::currentDateTimeUtc(), middle - half, middle + half));
    std::set<std::pair<double,double>> custom;
    for (const auto& entry : bandPlan_.entries()) custom.emplace(entry.start, entry.end);
    for (const auto& item : BandPlan::referenceLabels()) {
        auto band = item.toMap();
        if (!custom.contains({band["start"].toDouble(), band["end"].toDouble()})) {
            band["name"] = QCoreApplication::translate("SDRX", band["name"].toString().toUtf8().constData());
            labels.append(band);
        }
    }
    return labels;
}
QString AppController::describeBand(double hz) const {
    QStringList details;
    auto matches = bandPlan_.matching(hz);
    std::stable_sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) { return a.end-a.start < b.end-b.start; });
    for (const auto& entry : matches) details << (entry.type.isEmpty() ? entry.name : entry.name + " · " + entry.type);
    for (const auto& item : BandPlan::referenceLabels()) {
        const auto band = item.toMap();
        const auto lo = band["start"].toDouble(), hi = band["end"].toDouble();
        if (lo == hi ? std::abs(hz - lo) < 0.5 : hz >= lo && hz < hi)
            details << QCoreApplication::translate("SDRX", band["name"].toString().toUtf8().constData());
    }
    details.removeDuplicates(); return details.join("  /  ");
}
bool AppController::cancelBandTransfer() {
    if (!bandWrite_) return true;
    auto expected=BandPlan::WriteState::Preparing;
    if (!bandWrite_->compare_exchange_strong(expected,BandPlan::WriteState::Cancelled)) return false;
    bandWrite_.reset();emit bandTransferChanged();return true;
}
bool AppController::requestBandTransfer(const QUrl& url,bool importing) {
    if (!url.isLocalFile() || !cancelBandTransfer()) return false;
    using State=BandPlan::WriteState;
    struct Result {BandPlan plan;QString error;};
    auto token=bandWrite_=std::make_shared<std::atomic<State>>(State::Preparing);
    auto job=new QFutureWatcher<Result>(this);
    connect(job,&QFutureWatcher<Result>::finished,this,[this,job,token,importing] {
        job->deleteLater();
        if (bandWrite_!=token || token->load()==BandPlan::WriteState::Cancelled) return;
        auto result=job->result();
        bandWrite_.reset();
        if (!result.error.isEmpty()) {
            emit errorOccurred((importing ? uiText("频段表导入失败：%1") : uiText("频段表导出失败：%1")).arg(result.error));
        } else if (importing) {
            bandPlan_=std::move(result.plan);
            bandPlanStatus_=bandPlan_.empty() ? UiStatus("使用内置常用频段参考") :
                UiStatus("已导入 %1 个自定义频段",{QString::number(bandCount())});
            emit bandPlanChanged();
        }
        emit bandTransferChanged();
    });
    const auto path=url.toLocalFile();
    const auto target=importing ? QDir(configDirectory_).filePath("bandplan.json") : path;
    job->setFuture(QtConcurrent::run([path,target,token,importing,plan=importing ? BandPlan{} : bandPlan_]() mutable {
        Result result{std::move(plan),{}};
        if (token->load()==State::Cancelled) return result;
        if (importing && !result.plan.loadFile(path,&result.error)) return result;
        if (token->load()!=State::Cancelled) result.plan.saveFile(target,&result.error,token.get());
        return result;
    }));
    emit bandTransferChanged();return true;
}
bool AppController::importBandPlan(const QUrl& url) {
    if (!cancelBandTransfer()) return false;
    if (!url.isLocalFile()) { emit errorOccurred(uiText("请选择本地 JSON 或 SDR# XML 频段表")); return false; }
    BandPlan imported; QString error;
    if (!imported.loadFile(url.toLocalFile(),&error) || !imported.saveFile(QDir(configDirectory_).filePath("bandplan.json"),&error)) {
        emit errorOccurred(uiText("频段表导入失败：%1").arg(error)); return false;
    }
    bandPlan_ = std::move(imported);
    bandPlanStatus_ = bandPlan_.empty() ? UiStatus("使用内置常用频段参考")
                                    : UiStatus("已导入 %1 个自定义频段", {QString::number(bandPlan_.entries().size())});
    emit bandPlanChanged(); return true;
}
bool AppController::exportBandPlan(const QUrl& url) {
    if (!url.isLocalFile()) { emit errorOccurred(uiText("请选择本地导出路径")); return false; }
    QString error;
    if (!bandPlan_.saveFile(url.toLocalFile(),&error)) { emit errorOccurred(uiText("频段表导出失败：%1").arg(error)); return false; }
    return true;
}
void AppController::clearBandPlan() {
    if (!cancelBandTransfer()) return;
    BandPlan empty; QString error;
    if (!empty.saveFile(QDir(configDirectory_).filePath("bandplan.json"),&error)) { emit errorOccurred(uiText("频段表保存失败：%1").arg(error)); return; }
    bandPlan_.clear();
    bandPlanStatus_ = "已清空自定义频段表，恢复内置参考";
    emit bandPlanChanged();
}
bool AppController::selectBand(int index) {
    if (index<0 || index>=bandPlan_.entries().size()) return false;
    const auto entry=bandPlan_.entries().at(index);
    const double frequency = (entry.start + entry.end) * 0.5;
    if (!entry.hasPreset) return tuneActive(frequency);
    if (!applyActivePreset(frequency, entry.mode.toStdString(), entry.bandwidth)) return false;
    setFrequencyStep(entry.step);
    return true;
}
bool AppController::applyActivePreset(double frequency, const std::string& mode, double bandwidth) {
    const double width = std::clamp(bandwidth, std::min(minimumBandwidth(mode), sampleRate() * .4), maxBandwidthHz());
    if (activeVfo()) {
        const int id = activeVfo();
        auto& c = config_.auxiliary(id);
        const auto previous = c;
        c.frequency = frequency; c.mode = mode; c.bandwidth_hz = width;
        if (!applyChannel(id, true)) { c = previous; return false; }
        ensureTuneVisible();
        emit settingsChanged();
    } else {
        auto desired=config_.demod;
        desired.mode=mode; desired.bandwidth_hz=width;
        if (!tuneTo(frequency,&desired)) return false;
        emit demodChanged();
    }
    scheduleSave();
    return true;
}
SpectrumConfig AppController::spectrumConfig() const {
    const auto& display = config_.display;
    double fps = 0.0;
    if (display.view == 1) fps = display.spectrum_rate;
    else if (display.view == 2) fps = display.waterfall_rate;
    else if (display.spectrum_rate > 0.0 && display.waterfall_rate > 0.0)
        fps = std::max(display.spectrum_rate, display.waterfall_rate);
    return {display.fft_size, windowFromString(display.window), static_cast<float>(display.smoothing),
            static_cast<float>(display.spectrum_decay), fps, true, display.fft_overlap_percent, display.gpu_fft};
}
void AppController::applySpectrumConfig() {
    if (engine_) engine_->setSpectrumConfig(spectrumConfig());
}
void AppController::applyDisplaySettings() {
    if (!spectrumItem_) return;
    const auto& display = config_.display;
    spectrumItem_->setDisplayOptions(display.view, display.theme == 1 ? 2 : 0, display.fill_style, display.spectrum_colormap,
        QColor(qstr(display.spectrum_low)), QColor(qstr(display.spectrum_high)),
        QColor(qstr(display.waterfall_low)), QColor(qstr(display.waterfall_high)),
        display.spectrum_rate, display.waterfall_attack, display.waterfall_decay);
    spectrumItem_->setDbRange(dbMin(), dbMax());
    spectrumItem_->setWaterfallRange(display.waterfall_independent ? display.waterfall_db_min : dbMin(),
                                     display.waterfall_independent ? display.waterfall_db_max : dbMax());
    spectrumItem_->setColormap(colormap()); spectrumItem_->setColorTrace(config_.display.color_trace);
    spectrumItem_->setZoom(zoom()); spectrumItem_->setViewOffset(viewOffset()); spectrumItem_->setPeakHold(peakHold());
    spectrumItem_->setWaterfallPaused(waterfallPaused()); spectrumItem_->setWaterfallRate(waterfallRate()); spectrumItem_->setSplitFraction(splitFraction());
}
void AppController::attachSpectrumItem(QObject* item) { spectrumItem_ = qobject_cast<SpectrumItem*>(item); applyDisplaySettings(); }
void AppController::rebuildSource() {
    cancelDailyForSourceChange();
    const bool wasRunning = running_; setScanning(false); createEngine();
    if (wasRunning) start(); refreshStats(); scheduleSave();
}
void AppController::start() {
    if (engine_) {
        const auto* hw=dynamic_cast<const SoapySource*>(&engine_->source());
        if (hw && !hw->isOpen()) destroyEngine();
    }
    if (!engine_) createEngine();
    if (!engine_) { emit errorOccurred(sourceOpenError_.isEmpty() ? deviceStatus() : sourceOpenError_); return; }
    reconnectWanted_=networkSource() && config_.source.autoReconnect;
    if (engine_->running()) return;
    lastReportedEngineError_.clear();
    audioOk_ = engine_->start(enableAudio_); running_ = engine_->running();
    if (!running_) emit errorOccurred(uiText("接收启动失败：%1").arg(uiText(engine_->lastError().c_str())));
    else if (!audioOk_) emit errorOccurred(uiText("音频设备不可用，仍可观察频谱和录制 IQ：%1").arg(qstr(engine_->stats().audioError)));
    emit runningChanged(); refreshStats();
}
void AppController::stop() {
    stopTrigger();
    density_.store({});
    if (const auto original = rdsAf_.cancel(tunedFrequency())) tuneTo(*original);
    cancelDailyForSourceChange();
    retryTimer_.stop(); reconnectWanted_=false; retryDelay_=1000; setScanning(false);
    if (engine_) engine_->stop(); running_ = false; emit runningChanged(); refreshStats();
}
void AppController::toggleRunning() { if (running_ || reconnectPending()) stop(); else start(); }
double AppController::demoStationHz() const {
    return kDemoReferenceHz + (demoIndex() == 2 ? 0.0 : kDemoVoiceOffsetHz);
}
void AppController::recallDemoStation() {
    if (sourceIndex() != 0) return;
    setCenterFrequency(kDemoReferenceHz);
    setActiveVfo(0);
    tuneTo(demoStationHz());
}
void AppController::setDemoIndex(int index) {
    if (index < 0 || index > 6 || (index == demoIndex() && sourceIndex() == 0)) return;
    cancelDailyForSourceChange();
    if (sourceIndex() != 0) rememberSourceCenter();
    config_.demo_index = index; config_.source.demo_mode = demoNames[index]; config_.source.type = "demo";
    config_.source.sample_rate = index == 2 ? 480000.0 : 240000.0;
    const int mode = index == 6 ? 0 : index;
    config_.demod.mode = modeNames[mode]; config_.demod.bandwidth_hz = modeBandwidths[mode];
    config_.source.center_frequency = kDemoReferenceHz;
    config_.demod.offset_hz = demoStationHz() - kDemoReferenceHz;
    config_.display.zoom = 0.0; config_.display.view_offset_hz = 0.0;
    rebuildSource(); emit displayChanged();
}
bool AppController::normalizeRemoteAddress(const QString& text, QString* normalized) {
    QString address = text.trimmed();
    if (address.isEmpty()) { if (normalized) normalized->clear(); return true; }
    if (address.size() > 1024 || address.contains(QRegularExpression(QStringLiteral("[\\s\\p{C},=@?#%\\\\]")))) return false;
    const bool hasScheme = address.contains("://");
    if (!hasScheme) {
        // A bare IPv6 literal has no port. Brackets are required to specify
        // an IPv6 port, so the last address group is never mistaken for one.
        if (!address.startsWith('[') && address.count(':') > 1) address = '[' + address + ']';
        address.prepend("tcp://");
    }
    QUrl url(address, QUrl::StrictMode);
    if (!url.isValid() || url.scheme().compare("tcp", Qt::CaseInsensitive) != 0 || url.host().isEmpty()
        || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() || !url.path().isEmpty()) return false;
    const QString authority = address.mid(address.indexOf("://") + 3);
    QString portText;
    if (authority.startsWith('[')) {
        const int close = authority.indexOf(']');
        if (close < 0 || !url.host().contains(':')) return false;
        const QString suffix = authority.mid(close + 1);
        if (!suffix.isEmpty()) {
            if (!suffix.startsWith(':')) return false;
            portText = suffix.mid(1);
            if (portText.isEmpty()) return false;
        }
    } else {
        if (authority.count(':') > 1) return false;
        if (authority.contains(':')) { portText = authority.section(':', 1); if (portText.isEmpty()) return false; }
        const QString rawHost=authority.section(':',0,0);
        // Validate numeric IPv4 spelling before QUrl can normalize shortened
        // or octal-looking forms into a different address.
        if (QRegularExpression(QStringLiteral("^[0-9.]+$")).match(rawHost).hasMatch()) {
            const auto octets=rawHost.split('.');
            if (octets.size()!=4) return false;
            for (const QString& octet : octets) {
                bool ok=false; const int value=octet.toInt(&ok);
                if (!ok || value>255 || (octet.size()>1 && octet.startsWith('0'))) return false;
            }
        }
        const QString host = QString::fromLatin1(QUrl::toAce(url.host()));
        if (host.isEmpty() || host.size() > 253) return false;
        const QStringList labels = host.split('.');
        static const QRegularExpression labelExpression(QStringLiteral("^[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?$"));
        for (const QString& label : labels) if (!labelExpression.match(label).hasMatch()) return false;
        if (host.contains('.') && QRegularExpression(QStringLiteral("^[0-9.]+$")).match(host).hasMatch()) {
            if (labels.size() != 4) return false;
            for (const QString& octet : labels) {
                bool ok = false; const int value = octet.toInt(&ok);
                if (!ok || value > 255 || (octet.size() > 1 && octet.startsWith('0'))) return false;
            }
        }
        url.setHost(host.toLower());
    }
    int port = 55132;
    if (!portText.isEmpty()) {
        if (!QRegularExpression(QStringLiteral("^[0-9]{1,5}$")).match(portText).hasMatch()) return false;
        bool ok = false; port = portText.toInt(&ok); if (!ok || port < 1 || port > 65535) return false;
    }
    url.setScheme("tcp"); url.setPort(port);
    if (normalized) *normalized = url.toString(QUrl::FullyEncoded);
    return true;
}
void AppController::setRemoteAddress(const QString& value) {
    applyRemoteAddress(value);
}
bool AppController::applyRemoteAddress(const QString& value) {
    QString address;
    if (!normalizeRemoteAddress(value, &address)) {
        emit errorOccurred(uiText("远程地址无效。使用主机:端口、tcp://主机:端口或 [IPv6]:端口；端口范围 1–65535，不含路径、账号或查询参数。")); return false;
    }
    if (address != remoteAddress_) { remoteAddress_ = address; emit devicesChanged(); }
    return true;
}
bool AppController::configureRtlTcp(const QString& host, int port, const QString& rate,
                                    double gain, int ppm, bool tunerAgc) {
    if (sourceIndex() != 3 || running_) return false;
    QString address = host.trimmed();
    if (address.startsWith('[') && address.endsWith(']')) address = address.sliced(1, address.size() - 2);
    QHostAddress ip;
    if (!ip.setAddress(address)) {
        const auto ace = QUrl::toAce(address);
        static const QRegularExpression hostname(QStringLiteral(R"(^[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?(?:\.[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?)*\.?$)"));
        if (ace.isEmpty() || ace.size() > 253 || !hostname.match(QString::fromLatin1(ace)).hasMatch()) {
            emit errorOccurred(uiText("请输入 RTL-TCP 主机名或 IP 地址，不含协议或端口")); return false;
        }
        address = QString::fromLatin1(ace);
    }
    double hz = 0.0;
    if (port < 1 || port > 65535) { emit errorOccurred(uiText("RTL-TCP 端口必须介于 1 和 65535")); return false; }
    if (!tryParseSampleRate(rate, hz) || hz > 3200000.0 || hz < 225001.0 || hz != std::floor(hz)
        || !validRtlTcpRate(static_cast<int>(hz))) {
        emit errorOccurred(uiText("RTL-TCP 采样率须为 225001–300000 或 900001–3200000 Sa/s 的整数")); return false;
    }
    if (!std::isfinite(gain) || gain < -20.0 || gain > 60.0 || ppm < -200 || ppm > 200) {
        emit errorOccurred(uiText("RTL-TCP 增益须为 −20 至 60 dB，频率校正须为 −200 至 200 ppm")); return false;
    }
    const RtlTcpSettings settings{address.toStdString(), port, static_cast<int>(hz), qRound(gain * 10.0), ppm, tunerAgc};
    const auto& previous = config_.source.rtlTcp;
    if (settings.host != previous.host || settings.port != previous.port || settings.sampleRate != previous.sampleRate
        || settings.gainTenthsDb != previous.gainTenthsDb || settings.ppm != previous.ppm || settings.tunerAgc != previous.tunerAgc) {
        config_.source.rtlTcp = settings;
        rebuildSource();
    }
    return engine_ != nullptr;
}
void AppController::setRequestedSampleRate(double value) {
    if (!std::isfinite(value)) return;
    if (value < 24000.0 || value > kMaxSourceSampleRate) { emit errorOccurred(uiText("采样率须介于 24 kSa/s 和 100 MSa/s 之间")); return; }
    if (sourceIndex() == 1 || sourceIndex() >= 3 || std::abs(value - requestedSampleRate()) < 0.5) return;
    if (sourceIndex() != 2) {
        config_.source.sample_rate = value;
        rebuildSource();
        return;
    }
    if (running_) { emit errorOccurred(uiText("请停止接收后再修改设备采样率")); return; }
    if (deviceCapabilities_.known && !deviceCapabilities_.supportsSampleRate(value)) {
        emit errorOccurred(uiText("设备未声明支持该采样率，请选择设备列表中的速率或支持范围内的值")); return;
    }
    const double previous = config_.source.soapy_sample_rate;
    const bool wasOpen = engine_ != nullptr;
    config_.source.soapy_sample_rate = value;
    rebuildSource();
    if (wasOpen && !engine_) {
        config_.source.soapy_sample_rate = previous;
        rebuildSource();
    }
}
bool AppController::applySampleRate(const QString& text) {
    double value = 0.0;
    if (!tryParseSampleRate(text, value)) { emit errorOccurred(uiText("采样率格式无效。可输入 30720000、30.72 MSa/s 或 240 kSa/s")); return false; }
    setRequestedSampleRate(value);
    return std::abs(requestedSampleRate() - value) < 0.5;
}
void AppController::setCenterFrequency(double hz) {
    if (!std::isfinite(hz) || hz < 1.0 || hz >= 1.0e10 || std::abs(hz - centerFrequency()) < 0.5) return;
    changeCenter(hz,std::nullopt,config_.demod);
}
bool AppController::changeCenter(double hz,std::optional<double> target,const DemodConfig& desired) {
    SoapyRetune request;
    if (target) {
        const auto [low,high]=tuningRange(tuningLimitRate(),desired.bandwidth_hz,desired.mode);
        request.minimum=std::max(request.minimum,*target-high);
        request.maximum=std::min(request.maximum,*target-low);
    }
    bool restoringGain=false;
    if (!daily_ && sourceIndex()==2 && config_.source.remember_band_gain && deviceGainSupported() && !hardwareAgc()) {
        request.gainForCenter=[&,previous=gainBandKey()](double actual)->std::optional<double>{
            const auto key=gainBandKey(actual);
            const auto it=config_.source.bandGains.find(key);
            if (key==previous || it==config_.source.bandGains.end()) return {};
            restoringGain=true;
            return std::clamp(it->second,deviceGainMin(),deviceGainMax());
        };
    }
    const bool hadSecondary=config_.secondary.enabled;
    const auto commit=[&](double actual){
        if (sourceIndex()==2) requestedCenterHz_=hz;
        config_.source.center_frequency=actual;
        config_.demod=desired;
        if (target) config_.demod.offset_hz=*target-actual;
        if (engine_) {
            engine_->setDemodParams(demodParamsFromConfig());
            for (int id=1;id<kMaxVfos;++id) if (config_.hasVfo(id)) applyChannel(id,false,true);
        }
    };
    if (engine_) {
        if (!engine_->setCenterFrequency(hz,request,commit)) { reportSourceFailure(); return false; }
    } else commit(hz);
    if (restoringGain) {
        config_.source.frontend.gainStages.clear();
        readBackDeviceSettings(); requestedGainDb_=deviceGain(); emit devicesChanged();
    }
    if (hadSecondary && !config_.secondary.enabled) { updateAudioRoutesAfterRemoval(); emit settingsChanged(); }
    if (spectrumItem_) spectrumItem_->clearHistory();
    emit tuningChanged(); scheduleSave(); return true;
}
bool AppController::tuneTo(double hz,const DemodConfig* preset) {
    if (!std::isfinite(hz) || hz < 1.0 || hz >= 1.0e10) { emit errorOccurred(uiText("频率必须介于 1 Hz 和 10 GHz 之间")); return false; }
    if ((sourceIndex() == 3 || sourceIndex() == 4) && hz > kRtlTcpMaxFrequency) { emit errorOccurred(uiText("频率超过当前协议的 32 位范围")); return false; }
    const auto& desired=preset ? *preset : config_.demod;
    const auto [low, high] = tuningRange(tuningLimitRate(), desired.bandwidth_hz, desired.mode);
    const double offset = hz - centerFrequency();
    if (offset < low || offset > high) {
        if (freeTuning() && engine_) {
            // Preserve the demo VFO position on a free-tuning jump. Only the
            // receiver moves; the requested RF may now contain just noise.
            double newOffset = std::clamp(sourceIndex() == 0 ? tunedOffset() : 0.0, low, high);
            if (hz - newOffset < 1.0 || hz - newOffset >= 1e10) newOffset = 0.0;
            const double newCenter = hz - newOffset;
            if (!changeCenter(newCenter,hz,desired)) return false;
        } else {
            emit errorOccurred(uiText("目标超出当前 IQ 覆盖范围（%1 至 %2）。文件可手动修改中心频率标定（不改变样本内容）；演示可开启自由调谐。")
                               .arg(formatFrequency(centerFrequency() + low), formatFrequency(centerFrequency() + high))); return false;
        }
    } else if (preset) {
        config_.demod=desired; config_.demod.offset_hz=offset;
        applyDemodParams(); emit tuningChanged(); scheduleSave();
    } else setTunedOffset(offset);
    ensureTuneVisible(); return true;
}
void AppController::setTunedFrequency(double hz) { tuneTo(hz); }
void AppController::setTunedOffset(double hz) {
    if (!std::isfinite(hz)) return;
    const auto [low, high] = tuningRange(tuningLimitRate(), bandwidthHz(), config_.demod.mode);
    hz = std::clamp(hz, low, high); if (std::abs(hz - tunedOffset()) < 0.01) return;
    config_.demod.offset_hz = hz; applyDemodParams(); emit tuningChanged(); scheduleSave();
}
void AppController::setFrequencyStep(double value) { if (!std::isfinite(value)) return; config_.frequency_step = std::clamp(value, 1.0, 1.0e8); emit tuningChanged(); scheduleSave(); }
void AppController::setDemodIndex(int index) {
    if (index < 0 || index >= demodModes().size() || index == demodIndex()) return;
    config_.demod.mode = demodModes()[index].toStdString(); config_.demod.bandwidth_hz = std::clamp(modeDefaultBandwidth(index), minimumBandwidth(config_.demod.mode,tuningLimitRate()), maxBandwidthHz());
    setTunedOffset(tunedOffset()); applyDemodParams(); emit demodChanged(); scheduleSave();
}
void AppController::selectMode(const QString& mode) { const int index = static_cast<int>(demodModes().indexOf(mode.toUpper())); if (index >= 0) setDemodIndex(index); }
void AppController::setBandwidthHz(double hz) {
    if (!std::isfinite(hz)) return;
    const double maximum = maxBandwidthHz();
    config_.demod.bandwidth_hz = std::clamp(hz, std::min(minimumBandwidth(config_.demod.mode), sampleRate() * 0.4), maximum);
    setTunedOffset(tunedOffset()); applyDemodParams(); emit demodChanged(); scheduleSave();
}
void AppController::setDeemphasis(bool value) { config_.audio.deemphasis = value; applyDemodParams(); emit demodChanged(); scheduleSave(); }
void AppController::setVolume(double value) { if (!std::isfinite(value)) return; config_.audio.volume = std::clamp(value, 0.0, 1.0); applyDemodParams(); emit audioChanged(); scheduleSave(); }
void AppController::setSquelchDb(double value) { if (!std::isfinite(value)) return; (activeVfo() ? config_.auxiliary(activeVfo()).squelch_db : config_.audio.squelch_db) = std::clamp(value, -140.0, 0.0); applyDemodParams(); emit audioChanged(); scheduleSave(); }
void AppController::setMuted(bool value) { config_.audio.muted = value; applyDemodParams(); emit audioChanged(); scheduleSave(); }
void AppController::setAgcEnabled(bool value) {
    config_.audio.agc_enabled = value;
    applyDemodParams();
    emit audioChanged();
    scheduleSave();
}
bool AppController::learnAgcThreshold() {
    const double level = engine_ ? engine_->audioLevelDb(activeVfo()) : -180.0;
    if (!receiveReady() || !lastStats_.channels[activeVfo()].open
        || demodModes().value(activeMode()) == "RAW" || level < -95.0) {
        emit errorOccurred(uiText("请先调谐到有可测音频的信号，再学习 AGC 门限"));
        return false;
    }
    return setSetting("audio.agc_threshold_db", std::clamp(std::round(level - 3.0), -100.0, 0.0));
}
void AppController::setDbMin(double value) { if (!std::isfinite(value)) return; config_.display.db_min = std::clamp(value, -200.0, dbMax() - 10.0); applyDisplaySettings(); emit displayChanged(); scheduleSave(); }
void AppController::setDbMax(double value) { if (!std::isfinite(value)) return; config_.display.db_max = std::clamp(value, dbMin() + 10.0, 20.0); applyDisplaySettings(); emit displayChanged(); scheduleSave(); }
void AppController::setColormap(int value) { config_.display.colormap = std::clamp(value, 0, 5); applyDisplaySettings(); emit displayChanged(); scheduleSave(); }
void AppController::setFftSize(int value) {
    const auto power = std::bit_ceil(static_cast<unsigned>(std::clamp(value, kMinDisplayFftSize, kMaxFftSize)));
    if (static_cast<int>(power) == fftSize()) return;
    config_.display.fft_size = power;
    if (spectrumItem_) spectrumItem_->clearHistory();
    spectrumTimer_.start();
    emit displayChanged();
    scheduleSave();
}
void AppController::setSmoothing(double value) { if (!std::isfinite(value)) return; config_.display.smoothing = std::clamp(value, 0.0, 0.95); spectrumTimer_.start(); emit displayChanged(); scheduleSave(); }
void AppController::setZoom(double value) {
    zoomAt(value, 0.5);
}
void AppController::fitTuningToRate(double rate) {
    config_.demod.bandwidth_hz = std::clamp(bandwidthHz(),
        std::min(minimumBandwidth(config_.demod.mode), rate * 0.4), maximumBandwidth(rate));
    const auto [low, high] = tuningRange(rate, bandwidthHz(), config_.demod.mode);
    config_.demod.offset_hz = std::clamp(tunedOffset(), low, high);
    clampViewToSource(rate);
}
void AppController::clampViewToSource(double sourceRate) {
    const double factor = effectiveSpectrumZoom(config_.display.zoom, sourceRate);
    if (config_.display.zoom != 0.0) config_.display.zoom = factor;
    const double limit = spectrumPanLimit(sourceRate, factor);
    config_.display.view_offset_hz = std::clamp(std::isfinite(viewOffset()) ? viewOffset() : 0.0, -limit, limit);
}
void AppController::setViewOffset(double value) {
    if (std::isfinite(value)) setViewport(config_.display.zoom, value);
}
void AppController::setViewport(double storedZoom, double requestedOffset) {
    const double rate = sampleRate();
    const double limit = sampleRatePending() ? kMaxSourceSampleRate * 0.5
        : spectrumPanLimit(rate, effectiveSpectrumZoom(storedZoom, rate));
    const double offset = std::clamp(requestedOffset, -limit, limit);
    if (viewOffset() == offset && config_.display.zoom == storedZoom) return;
    config_.display.zoom = storedZoom;
    config_.display.view_offset_hz = offset;
    applyDisplaySettings(); emit displayChanged(); if (broadcasts_.size() || (nearby_ && !nearby_->view().isEmpty())) emit bandPlanChanged(); scheduleSave();
}
void AppController::setPeakHold(bool value) { config_.display.peak_hold = value; applyDisplaySettings(); emit displayChanged(); scheduleSave(); }
void AppController::setWaterfallPaused(bool value) { waterfallPaused_ = value; applyDisplaySettings(); emit displayChanged(); }
void AppController::setWaterfallRate(double value) {
    if (!std::isfinite(value)) return;
    const double rate = value == 0.0 ? 0.0 : std::clamp(value, 1.0, double(kMaxDisplayRefreshRate));
    if (rate == waterfallRate()) return;
    config_.display.waterfall_rate = rate;
    spectrumTimer_.start();
    applyDisplaySettings();
    emit displayChanged();
    scheduleSave();
}
void AppController::setSplitFraction(double value) { if (!std::isfinite(value)) return; config_.display.split_fraction = std::clamp(value,kMinSplitFraction,kMaxSplitFraction); applyDisplaySettings(); emit displayChanged(); scheduleSave(); }
void AppController::centerView() { setViewOffset(activeFrequency() - centerFrequency()); }
void AppController::resetPeakHold() { if (spectrumItem_) spectrumItem_->resetPeakHold(); }
void AppController::resetDisplayLevels() {
    const DisplayConfig defaults;
    config_.display.db_min = defaults.db_min;
    config_.display.db_max = defaults.db_max;
    applyDisplaySettings(); emit displayChanged(); scheduleSave();
}
void AppController::ensureTuneVisible() {
    if (!sampleRatePending() && std::abs(activeFrequency() - centerFrequency() - viewOffset()) > sampleRate() / zoom() * 0.45)
        centerView();
}
void AppController::tuneAt(double fraction) { if (std::isfinite(fraction)) tuneActive(centerFrequency() + viewOffset() + (std::clamp(fraction, 0.0, 1.0) - 0.5) * sampleRate() / zoom()); }
void AppController::nudgeTuning(double deltaHz) { if (std::isfinite(deltaHz)) tuneActive(activeFrequency() + deltaHz); }
void AppController::resetTuning() { tuneActive(centerFrequency()); centerView(); }
bool AppController::parseFrequency(const QString& text, double* hz, Unitless units) {
    // Validate the original separators first. A decimal comma such as "95,5"
    // must never silently turn into a different RF frequency.
    static const QRegularExpression expression(QStringLiteral(
        R"(^\s*([+]?(?:(?:[0-9]{1,3}(?:,[0-9]{3})+|[0-9]+(?:_[0-9]+)*)(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?)\s*(GHz|MHz|kHz|Hz)?\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = expression.match(text);
    if (!match.hasMatch()) return false;
    QString number = match.captured(1);
    number.remove(',').remove('_');
    bool ok = false;
    double value = QLocale::c().toDouble(number, &ok);
    if (!ok || !std::isfinite(value)) return false;
    const QString unit = match.captured(2).toLower();
    if (unit == "ghz") value *= 1e9; else if (unit == "mhz") value *= 1e6; else if (unit == "khz") value *= 1e3;
    else if (unit.isEmpty() && units == Unitless::Frequency && value < 10000.0) value *= 1e6;
    if (!std::isfinite(value) || value < 1.0 || value >= 1e10) return false;
    if (hz) *hz = value; return true;
}
QString AppController::frequencyPreview(const QString& text, bool step) const {
    double hz = 0;
    if (!parseFrequency(text, &hz, step ? Unitless::Hz : Unitless::Frequency)) return {};
    return QString::number(hz, 'g', 14) + " Hz";
}
bool AppController::applyCenterFrequency(const QString& text) {
    double hz = 0.0; if (!parseFrequency(text, &hz)) { emit errorOccurred(uiText("频率格式无效。可输入 100.025 MHz、125 kHz 或 6000 Hz。")); return false; }
    setCenterFrequency(hz); return std::abs(centerFrequency() - hz) < 1.0;
}
bool AppController::applyTunedFrequency(const QString& text) {
    double hz = 0.0; if (!parseFrequency(text, &hz)) { emit errorOccurred(uiText("频率格式无效。请用小数点，或明确填写 Hz / kHz / MHz / GHz。")); return false; }
    return tuneActive(hz);
}
QString AppController::formatFrequency(double hz) const {
    const double magnitude = std::abs(hz);
    if (magnitude >= 1e6) return QString::number(hz / 1e6, 'f', 6) + " MHz";
    if (magnitude >= 1e3) return QString::number(hz / 1e3, 'f', 3) + " kHz";
    return QString::number(hz, 'f', 0) + " Hz";
}
void AppController::postFrame(SpectrumFrameLease frame, std::uint64_t generation) {
    if (spectrumMonitor_->enabled()) spectrumMonitor_->observe(*frame);
    if (auto density=density_.load(std::memory_order_relaxed)) density->observe(*frame);
    if (shuttingDown_.load(std::memory_order_relaxed) || !frameCoalescer_.push(std::move(frame))) return;
    QMetaObject::invokeMethod(this, [this, generation]() {
        if (shuttingDown_.load() || generation != engineGeneration_) return;
        if (auto latest = frameCoalescer_.take()) handleFrame(latest);
    }, Qt::QueuedConnection);
}
void AppController::handleFrame(const std::shared_ptr<const SpectrumFrame>& frame) {
    if ((frame->rfRevision && (!engine_ || frame->rfRevision!=engine_->rfRevision())) ||
        frame->fftSize != config_.display.fft_size || frame->sampleRate != sampleRate()
        || (frame->centerFrequency != 0.0 && std::abs(frame->centerFrequency - centerFrequency()) >= 0.5)) return;
    if (scanning_ && config_.scan.peakSkip && !frame->db.empty()) {
        const auto& bins = frame->instantaneousDb();
        std::array<float, 129> levels;
        for (std::size_t i = 0; i < levels.size(); ++i) levels[i] = bins[i * bins.size() / levels.size()];
        if (std::all_of(levels.begin(), levels.end(), [](float level) { return std::isfinite(level); })) {
            auto middle = levels.begin() + levels.size() / 2;
            std::nth_element(levels.begin(), middle, levels.end());
            scanNoiseDb_ = *middle;
            scanFrame_ = frame;
            scanFrameAt_ = scanClock_.elapsed();
        } else scanFrame_.reset();
    }
    if (spectrumItem_) spectrumItem_->pushFrame(frame);
}
void AppController::refreshStats() {
    const bool oldAudioRecording = recordingAudio(), oldIqRecording = recordingIq();
    const double previousRate = lastStats_.source.sampleRate;
    const bool previouslyReady = lastStats_.sourceReady;
    const auto previousHold=lastStats_.calibrationHold,previousClip=lastStats_.adcOverload;
    const auto previousReceiving=lastStats_.channels[activeVfo()].receiving;
    lastStats_ = engine_ ? engine_->stats() : EngineStats{};
    lastStats_.receiverId=receiverId_;
    const auto& effect=audioEffects_[effectRoute_+1];
    const bool bypassed=effect && effect->bypassed();
    if (bypassed!=lastEffectBypass_) {lastEffectBypass_=bypassed;emit audioEffectChanged();}
    updateRecordingTimers();
    const bool nowRunning = engine_ && engine_->running();
    if (dual_) pollDual();
    if (!nowRunning && trigger_ && trigger_->armed()) stopTrigger();
    if (followingP25()) pollTrunk();
    if (!nowRunning && bankCancel_) *bankCancel_=true;
    if (burstArmed_) {
        const auto error=burstWorker_->status().error;
        if (!nowRunning || scanning_ || std::abs(centerFrequency()-burstCenter_)>=.5 || !error.empty()) clearBursts();
        if (!error.empty()) emit errorOccurred(uiText(error.c_str()));
    }
    if (lastStats_.sourceReady && lastStats_.samplesRead) retryDelay_=1000;
    if (!nowRunning && reconnectWanted_ && !retryTimer_.isActive()) {
        retryTimer_.start(retryDelay_); retryDelay_=std::min(retryDelay_*2,30000);
    }
    if (nowRunning != running_) { running_ = nowRunning; emit runningChanged(); }
    if (!running_ && scanning_) setScanning(false);
    syncFrontendFormat(previousRate, previouslyReady);
    if (running_) { pollAfc(); pollRdsAf(); }
    if (powerMeasurement_) updatePowerMeasurement();
    else if (previousHold!=lastStats_.calibrationHold || previousClip!=lastStats_.adcOverload ||
             previouslyReady!=lastStats_.sourceReady || previousReceiving!=lastStats_.channels[activeVfo()].receiving ||
             (!config_.display.calibration.references().empty() && nextCurveCheck_<=QDateTime::currentSecsSinceEpoch())) {
        nextCurveCheck_=QDateTime::currentSecsSinceEpoch()+1;
        emit powerCalibrationChanged();
    }
    if (historyVfo_!=activeVfo() || historyHz_!=activeFrequency() || historyMode_!=activeMode() ||
        historyBandwidth_!=activeBandwidth() || !receiveReady()) {
        powerHistory_.clear(); historySamples_=0; historyVfo_=activeVfo(); historyHz_=activeFrequency();
        historyMode_=activeMode(); historyBandwidth_=activeBandwidth(); historyClock_.start();
    }
    const auto& meter=lastStats_.channels[activeVfo()];
    if (receiveReady() && meter.receiving && std::isfinite(meter.powerDb) && lastStats_.samplesRead!=historySamples_) {
        if (!historyClock_.isValid()) historyClock_.start();
        const auto t=historyClock_.elapsed(); historySamples_=lastStats_.samplesRead;
        while (!powerHistory_.empty() && (t-powerHistory_.front().toMap()["ms"].toLongLong()>60000 || powerHistory_.size()>=360)) powerHistory_.removeFirst();
        powerHistory_.append(QVariantMap{{"ms",t},{"db",meter.powerDb}});
    }
    signalDbfs_ = std::clamp(lastStats_.channelPowerDb, -180.0, 10.0);
    const QString engineError = uiSourceError(lastStats_.error.c_str()) + (lastStats_.recordingError.empty() ? QString{} : uiText("\n录制：") + uiText(lastStats_.recordingError.c_str()));
    if (!engineError.isEmpty() && engineError != lastReportedEngineError_) {
        lastReportedEngineError_ = engineError; emit errorOccurred(lastReportedEngineError_);
    }
    statsText_ = uiText("解调 DSP %1%   频谱 FFT %2%（%3 fps）   缓冲 %4 ms   丢样 %5")
                     .arg(dspLoad(), 0, 'f', 1).arg(fftLoad(), 0, 'f', 1).arg(fftFps(), 0, 'f', 1)
                     .arg(audioBufferMs(), 0, 'f', 0).arg(lastStats_.samplesDropped);
    emit statsChanged(); emit signalChanged();
    if (oldAudioRecording != recordingAudio() || oldIqRecording != recordingIq()) emit recordingChanged();
}
std::vector<PluginHealth> AppController::workerStats() const {
    auto result=pluginManager_.health();
    for (int id=-1;id<kMaxVfos;++id) if (const auto& effect=audioEffects_[id+1]) {
        auto health=effect->health();
        health.name=(id<0 ? std::string("VST3 Mix") : "VST3 VFO "+vfoName(id))+" · "+health.name;
        result.push_back(std::move(health));
    }
    return result;
}
void AppController::refreshDiagnostics() {
    pluginSummary_ = uiText(pluginManager_.summary().c_str());
    QStringList logs;
    for (const auto& entry : Log::recent(250)) logs << QStringLiteral("%1  %2  %3").arg(QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(entry.epochMs)).toString("HH:mm:ss.zzz"), levelTag(entry.level), qstr(entry.message));
    logText_ = logs.join('\n');
    QStringList lines;
    lines << QStringLiteral("SDRX %1 · Qt %2 · %3").arg(version(), QString::fromLatin1(qVersion()), QSysInfo::prettyProductName());
    lines << uiText("信号源：%1 · %2").arg(sourceName(), sampleRatePending() ? uiText("采样率待确认")
        : QStringLiteral("%1 Sa/s").arg(sampleRate(), 0, 'f', 0));
    lines << uiText("接收：%1 · %2 · 带宽 %3").arg(formatFrequency(tunedFrequency()), qstr(config_.demod.mode), formatFrequency(bandwidthHz()));
    lines << uiText("中心：%1 · 偏移 %2").arg(formatFrequency(centerFrequency()), formatFrequency(tunedOffset()));
    lines << uiText("音频：%1 · 缓冲 %2 ms · 欠载 %3").arg(audioDevice()).arg(audioBufferMs(), 0, 'f', 1).arg(lastStats_.audioUnderruns);
    const auto latencyLine=[&](QString label,const LatencyStats& v) {
        if (!v.samples) {lines << uiText("%1 · 暂无延迟样本").arg(label);return;}
        lines << uiText("%1 · 最近 %2 次 / %3 秒 · P50 %4 · P95 %5 · P99 %6 · 峰值 %7 ms")
            .arg(label).arg(v.samples).arg(v.spanMs*.001,0,'f',2)
            .arg(v.p50Ms,0,'f',2).arg(v.p95Ms,0,'f',2).arg(v.p99Ms,0,'f',2).arg(v.maxMs,0,'f',2);
    };
    const auto monitorLine=[&](QString label,const MonitorStats& m) {
        if (m.running || m.refills || m.callback.samples) {
            lines << uiText("%1 监听 · 水位 %2 ms · 时钟校正 %3 ppm · 重填 %4 次 · 余量 %5 ms")
                .arg(label).arg(m.bufferMs,0,'f',1).arg(m.correctionPpm,0,'f',1).arg(m.refills).arg(m.headroomMs,0,'f',1);
            latencyLine(uiText("输入至%1回调").arg(label),m.callback);
        }
    };
    monitorLine(uiText("主输出"),lastStats_.monitor);
    for (int i=0;i<kMaxVfos;++i) monitorLine("VFO "+QString(QChar('A'+i)),lastStats_.vfoMonitors[i]);
    lines << uiText("混音对齐丢弃：%1 立体声帧 · 频谱队列丢弃：%2 IQ 样本").arg(lastStats_.mixDroppedFrames).arg(lastStats_.spectrumQueueDropped);
    lines << uiText("设备溢出 %1 次（丢失样本数未知）").arg(lastStats_.sourceOverflows);
    lines << uiText("输入边界 %1 次 · DSP 复位 %2 次 · 旧配置丢弃 %3 样本")
        .arg(lastStats_.iqGapCount).arg(lastStats_.dspResets).arg(lastStats_.staleIq);
    if (sourceId()=="remoteiq") {
        const auto& loss=lastStats_.inputLoss;
        lines << uiText("远端纠错恢复 %1 片 · 丢失 %2 帧（已知 %3 样本，另有 %4 帧长度未知） · 重启 %5 次 · 本地队列丢弃 %6 样本")
            .arg(loss.repairedShards).arg(loss.lostFrames).arg(loss.lostFrameSamples).arg(loss.unknownFrames).arg(loss.restarts).arg(loss.queueDropped);
    }
    lines << uiText("频谱积压跳过 %1 个 FFT 窗口").arg(lastStats_.skippedFftWindows);
    lines << statsText_ << uiText("SIMD：%1 · CPU逻辑核 %2").arg(lastStats_.avx2 ? QStringLiteral("AVX2") : uiText("标量")).arg(QThread::idealThreadCount());
    if (lastStats_.bankChannels) lines << uiText("共享多相分信道：%1 路 VFO").arg(lastStats_.bankChannels)
        + QStringLiteral(" · %1 bins · %2×").arg(lastStats_.bankBins).arg(lastStats_.bankOversampling);
    lines << QStringLiteral("FFT · %1").arg(!lastStats_.running ? uiText("接收未运行")
        : lastStats_.gpuFft ? QStringLiteral("NVIDIA cuFFT") : QStringLiteral("CPU FFTW3f"));
    const bool fmMode = config_.demod.mode == "NFM" || config_.demod.mode == "WFM";
    const QString activeFm = !engine_ || !running_ ? uiText("接收未运行")
        : fmMode ? (lastStats_.avx2 ? QStringLiteral("AVX2") : FmDiscriminator::liquidAvailable() ? uiText("使用 liquid-dsp") : uiText("使用内置实现"))
                 : uiText("当前模式不使用 FM 解调");
    lines << uiText("FM 后端：%1 · %2").arg(qstr(FmDiscriminator::liquidStatus()), activeFm);
    lines << uiText("内置音频 AGC：%1 · 混音插件链：%2").arg(agcEnabled() ? uiText("已启用") : uiText("关闭"),
        config_.audio.plugins_enabled ? uiText("已启用") : uiText("关闭"));
    lines << uiText("已加载插件：%1").arg(pluginSummary_);
    lines << uiText("显示：FFT %1 · 缩放 %2× · 瀑布 %3 行/秒").arg(fftSize()).arg(zoom(), 0, 'f', 1).arg(waterfallRate(), 0, 'f', 0);
    const int guard=lastStats_.displayGuard;
    lines << (guard ? uiText("显示过载保护：级别 %1 · 上限 %2 帧/秒 · FFT 重叠 0%").arg(guard).arg(guard==1 ? 12 : 4)
                    : uiText("显示过载保护：正常"));
    lines << uiText("配置：%1%2").arg(configPath_, config_.writable ? QString{} : uiText("（只读保护，原文件未覆盖）"));
    lines << uiText("日志：%1").arg(logPath_) << uiText("录制目录：%1").arg(recordingDirectory());
    if (!lastStats_.error.empty()) lines << uiText("接收错误：%1").arg(uiText(lastStats_.error.c_str()));
    if (!lastStats_.audioError.empty()) lines << uiText("音频错误：%1").arg(audioError());
    if (!configWarning_.empty()) lines << uiText("配置提示：%1").arg(configWarning());
    if (!sourceWarning().isEmpty()) lines << sourceWarning();
    if (!sourceOpenError_.isEmpty()) lines << sourceOpenError_;
    const auto& s=lastStats_;
    lines << "" << uiText("接收机 #%1 · 本次运行 %2 秒 · 累计读取 %3 个 IQ 样本").arg(receiverId_).arg(s.elapsedSeconds,0,'f',2).arg(s.samplesRead);
    lines << uiText("当前缓冲余量 · 解调 %1 ms · 频谱 %2 ms").arg(s.dspHeadroomMs,0,'f',2).arg(s.spectrumHeadroomMs,0,'f',2);
    lines << uiText("源锁等待峰值 · 控制 %1 ms · 读取 %2 ms").arg(s.sourceControlPeakMs,0,'f',3).arg(s.sourceReadWaitPeakMs,0,'f',3);
    lines << uiText("IQ 写入队列 %1 字节 · 峰值 %2 字节 · 预录追赶 %3 ms · 丢弃 %4 帧")
        .arg(s.iqProgress.queueBytes).arg(s.iqProgress.peakQueueBytes).arg(s.iqProgress.catchupMs,0,'f',2).arg(s.iqProgress.droppedFrames);
    lines << uiText("本次累计丢弃 · 音频输出 %1 帧 · 音频录制 %2 帧").arg(s.audioDropped).arg(s.audioProgress.droppedFrames);
    if (!s.lastLossReason.empty()) lines << uiText("最近一次丢失 · 第 %1 秒 · %2").arg(s.lastLossSeconds,0,'f',3).arg(qstr(s.lastLossReason));
    if (const auto& t=s.tuning;t.network) {
        auto ms=[](double value){return value<0 ? QStringLiteral("—") : QString::number(value,'f',2);};
        lines << uiText("网络调谐 %1 · 往返 %2 ms · 稳定 %3 ms · 丢弃 %4 样本 · 长度未知 %5 包 · 重启 %6 次")
            .arg(qstr(t.state()),ms(t.roundTripMs),ms(t.settleMs)).arg(t.discarded).arg(t.unknownPackets).arg(t.restarts);
    }
    latencyLine(uiText("窗满至频谱发布"),s.fftPublication);
    latencyLine(uiText("窗满至画面提交"),s.presentation);
    lines << uiText("本机 FFT 线程 %1 · 进程预算 %2 · 在用 %3 · 峰值 %4")
        .arg(s.fftWorkers).arg(s.fftResources.budget).arg(s.fftResources.active).arg(s.fftResources.peak);
    lines << uiText("进程内存 · 空闲频谱帧 %1 MiB · 回看 %2 MiB")
        .arg(s.idleSpectrumBytes/1048576.,0,'f',1).arg(SpectrumItem::reviewStorageBytes()/1048576.,0,'f',1);
    for (const auto& w:workerStats()) {
        lines << uiText("%1 · 调用 %2 次 · 最近 %3 ms · 峰值 %4 ms · 超时 %5 · 旁路 %6 · 丢块 %7 · 故障 %8")
            .arg(qstr(w.name)+(w.alive ? QString{}:uiText("（已退出）"))).arg(w.calls).arg(w.lastMs,0,'f',3)
            .arg(w.peakMs,0,'f',3).arg(w.timeouts).arg(w.bypassed).arg(w.dropped).arg(w.faults);
    }
    diagnosticsText_ = lines.join('\n'); emit diagnosticsChanged();
}
void AppController::setDiagnosticsActive(bool value) { diagnosticsActive_ = value; if (value) refreshDiagnostics(); }
void AppController::scheduleSave() { if (config_.writable) saveTimer_.start(); }
void AppController::saveConfig() {
    if (!config_.writable) return;
    std::string error;
    auto persistent=config_;
    if (geo_ && geo_->automated()) {
        const auto job=geo_->task();
        if (job.contains("oldCenter") && !job.contains("closing")) {
            persistent.display.view_offset_hz=job["oldView"].toDouble();
            if (job["temporary"].toBool()) persistent.extraVfos.erase(job["vfo"].toInt());
            else if (job["vfo"].toInt()==0) {
                persistent.source.center_frequency=job["oldCenter"].toDouble();
                persistent.demod.offset_hz=job["oldHz"].toDouble()-persistent.source.center_frequency;
                persistent.demod.mode=job["oldMode"].toString().toStdString();
                persistent.demod.bandwidth_hz=job["oldWidth"].toDouble();
            }
        }
    }
    if (daily_ && daily_->tuned) {
        persistent.source.center_frequency=daily_->center;
        persistent.demod.offset_hz=daily_->offset;
        persistent.display.view_offset_hz=daily_->view;
    }
    bool conflict=false;
    if (persistent.save(fsPath(configPath_), &error,&conflict)) config_.adoptFileRevision(persistent);
    else {
        if (conflict) {
            configWarning_=error; config_.writable=false;
            emit localizedModelsChanged(); emit settingsChanged();
        }
        spdlog::error("Config save failed: {}",error);
        emit errorOccurred(uiText("设置保存失败：%1").arg(uiText(error.c_str())));
    }
}
void AppController::saveNow() { saveTimer_.stop(); saveConfig(); }
void AppController::copyDiagnostics() { refreshDiagnostics(); if (auto* clipboard = QGuiApplication::clipboard()) clipboard->setText(diagnosticsText_); }
void AppController::openConfigFolder() { QDesktopServices::openUrl(QUrl::fromLocalFile(configDirectory_)); }
void AppController::openLogFolder() { QDesktopServices::openUrl(QUrl::fromLocalFile(logDirectory_)); }
void AppController::setScanning(bool value) {
    if (value == scanning_) return;
    if (value && config_.scan.mode == 0 && config_.bookmarks.empty()) { emit errorOccurred(uiText("先收藏至少一个频率，或选择频段扫描")); return; }
    if (value && config_.scan.mode == 1 && !validateScanRange()) return;
    if (value && networkSource() && !receiveReady()) { emit errorOccurred(uiText("请先连接服务器并等待 IQ 数据，再开始扫描")); return; }
    if (value && !running_) start(); if (value && !running_) return;
    if (value && followingP25()) clearTrunk();
    if (value) setActiveVfo(0); // The scanner measures squelch on A.
    scanning_ = value; scanIndex_ = -1;
    scanPolicy_.reset(scanClock_.elapsed());
    scanFrame_.reset();
    if (value) {
        scanUndecided_=0;
        scanBaseMode_ = config_.demod.mode;
        scanBaseWidth_ = bandwidthHz();
        scanTimer_.start();
        advanceScan();
    }
    else { scanTimer_.stop(); scanStatus_ = "扫描已停止"; }
    emit scanningChanged();
}
void AppController::setScanHoldSeconds(double value) {
    if (!std::isfinite(value)) return;
    config_.scan.holdSeconds = std::clamp(value, 1.0, 120.0); scheduleSave(); emit scanningChanged();
}
void AppController::setScanMode(int value) {
    if (value < 0 || value > 1 || value == config_.scan.mode) return;
    setScanning(false); config_.scan.mode = value; scheduleSave();
    scanStatus_ = value == 0 ? "收藏扫描 · 按列表顺序轮巡" : "频段扫描 · 使用当前解调模式与带宽";
    emit scanningChanged();
}
bool AppController::configureScanRange(const QString& start, const QString& end, const QString& step) {
    double startHz = 0.0, endHz = 0.0, stepHz = 0.0;
    if (!parseFrequency(start, &startHz) || !parseFrequency(end, &endHz) || !parseFrequency(step, &stepHz, Unitless::Hz)
        || startHz > endHz || stepHz < 1.0 || std::floor((endHz - startHz) / stepHz) >= 100000.0) {
        emit errorOccurred(uiText("扫描范围无效：起始频率须不大于结束频率，步进至少 1 Hz，扫描点不超过 100000 个")); return false;
    }
    if (!freeTuning()) {
        const auto [low, high] = tuningRange(sampleRate(), bandwidthHz(), config_.demod.mode);
        if (startHz - centerFrequency() < low || endHz - centerFrequency() > high) {
            emit errorOccurred(uiText("演示和文件扫描范围必须位于当前 IQ 覆盖范围内（并预留通道带宽）")); return false;
        }
    }
    setScanning(false);
    scheduleSave();
    config_.scan.startHz = startHz; config_.scan.endHz = endHz; config_.scan.stepHz = stepHz;
    scanStatus_ = {"扫描范围已设置 · %1 至 %2", {formatFrequency(startHz), formatFrequency(endHz)}};
    emit scanningChanged(); return true;
}
bool AppController::validateScanRange() {
    if (!freeTuning()) {
        const auto [low, high] = tuningRange(sampleRate(), bandwidthHz(), config_.demod.mode);
        if (config_.scan.startHz - centerFrequency() < low || config_.scan.endHz - centerFrequency() > high) {
            emit errorOccurred(uiText("扫描范围超出当前 IQ 覆盖范围，请重新设置范围或通道带宽")); return false;
        }
    }
    return true;
}
QVariantMap AppController::scanOptions() const {
    const auto& s = config_.scan;
    QStringList labels;
    for (const auto hz : s.excludedHz) labels << QString::number(hz);
    return {{"dwellMs", s.dwellMs}, {"hangMs", s.hangMs}, {"peakSkip", s.peakSkip},
            {"autoMode", s.autoMode}, {"exclusions", labels.join(", ")}};
}
bool AppController::configureScanOptions(int dwellMs, int hangMs, bool peakSkip, bool autoMode, const QString& exclusions) {
    if (dwellMs < 20 || dwellMs > 10000 || hangMs < 0 || hangMs > 30000) return false;
    std::set<std::int64_t> frequencies;
    for (const auto& entry : exclusions.split(QRegularExpression("[,，;；\n]"), Qt::SkipEmptyParts)) {
        if (entry.trimmed().isEmpty()) continue;
        double hz = 0;
        if (!parseFrequency(entry, &hz, Unitless::Hz) || frequencies.size() >= 1024 || !validReceiveFrequency(std::round(hz))) {
            emit errorOccurred(uiText("排除列表最多 1024 个频率，用逗号分隔，默认单位 Hz"));
            return false;
        }
        frequencies.insert(std::llround(hz));
    }
    auto& s = config_.scan;
    s.dwellMs = dwellMs; s.hangMs = hangMs; s.peakSkip = peakSkip; s.autoMode = autoMode;
    s.excludedHz = std::move(frequencies);
    scheduleSave(); emit scanningChanged(); return true;
}
bool AppController::quietScanChannel(double hz, double width) const {
    if (!config_.scan.peakSkip || !scanFrame_ || scanClock_.elapsed() - scanFrameAt_ > 300) return false;
    const auto& frame = *scanFrame_;
    if (!engine_ || frame.rfRevision!=engine_->rfRevision() || frame.gapBefore || frame.timingUnknown ||
        engine_->source().tuneStatus().pending || frame.centerFrequency != centerFrequency() || frame.sampleRate != sampleRate()
        || frame.fftSize != config_.display.fft_size) return false;
    return ScanPolicy::quietPassband(frame.peakInput(), frame.sampleRate, hz - frame.centerFrequency,
                                     width, config_.demod.mode, scanNoiseDb_);
}
QString AppController::scanStatus() const {
    if (!scanUndecided_) return scanStatus_.text();
    return scanStatus_.text()+uiText(" · 未判定 %1 次，最近 %2").arg(scanUndecided_).arg(formatFrequency(scanUndecidedHz_));
}
void AppController::skipScan() { if (scanning_) advanceScan(); }
void AppController::scanNext() {
    if (!scanning_) return;
    if (!engine_) return;
    const auto reading = engine_->scanReading();
    const bool fresh=reading.sequence && reading.sequence!=scanReading_ &&
        std::abs(reading.tunedHz-tunedFrequency())<.5;
    if (reading.sequence) scanReading_=reading.sequence;
    const auto decision=scanPolicy_.observe(scanClock_.elapsed(),engine_->source().tuneStatus().pending,
        fresh,reading.open,static_cast<qint64>(config_.scan.holdSeconds*1000.0),
        config_.scan.dwellMs,config_.scan.hangMs);
    if (decision==ScanPolicy::Decision::Unresolved) {
        ++scanUndecided_;
        scanUndecidedHz_=tunedFrequency();
    }
    if (decision==ScanPolicy::Decision::Advance || decision==ScanPolicy::Decision::Unresolved) {
        advanceScan(); return;
    }
    if (decision==ScanPolicy::Decision::Holding) {
        const auto& e = reading.estimate;
        if (config_.scan.mode == 1 && config_.scan.autoMode && !scanClassified_ && reading.open && e.ready && e.confidence >= .70) {
            const char* mode = e.kind == SignalKind::Am ? "AM" : e.kind == SignalKind::Cw ? "CW" :
                e.kind == SignalKind::Fm ? (e.occupiedBandwidthHz > 40000 ? "WFM" : "NFM") : nullptr;
            if (mode) {
                scanClassified_ = true;
                if (config_.demod.mode != mode) setDemodIndex(demodModes().indexOf(QString::fromLatin1(mode)));
            }
        }
        if (config_.scan.recordOnHit) {
            // Freeze the centre before opening the normal, calibrated I/Q recorder.
            setScanning(false);
            if (!recordingIq()) toggleIqRecording();
            return;
        }
        const UiStatus status("遇信号保持 · %1 · 最长 %2 秒，可跳过",
                              {formatFrequency(tunedFrequency()), QString::number(config_.scan.holdSeconds, 'f', 0)});
        if (status != scanStatus_) { scanStatus_ = status; emit scanningChanged(); }
    }
}
void AppController::advanceScan() {
    if (!scanning_) return;
    scanClassified_ = false;
    scanReading_ = engine_ ? engine_->scanReading().sequence : 0;
    if (config_.scan.mode == 1) {
        if (config_.scan.autoMode && config_.demod.mode != scanBaseMode_) {
            config_.demod.mode = scanBaseMode_;
            config_.demod.bandwidth_hz = scanBaseWidth_;
            applyDemodParams(); emit demodChanged();
        }
        if (!validateScanRange()) { setScanning(false); return; }
        const int count = static_cast<int>(std::floor((config_.scan.endHz - config_.scan.startHz) / config_.scan.stepHz)) + 1;
        // Keep one conventional dwell after a group of quiet bins, so a stale or
        // unrepresentative spectrum cannot starve a range of real measurements.
        int quiet = 0, fallback = -1, selected = -1;
        for (int attempt = 0; attempt < count; ++attempt) {
            scanIndex_ = (scanIndex_ + 1) % count;
            const double hz = config_.scan.startHz + scanIndex_ * config_.scan.stepHz;
            if (config_.scan.excludedHz.contains(std::llround(hz))) continue;
            if (fallback < 0) fallback = scanIndex_;
            if (quiet++ < 32 && quietScanChannel(hz, bandwidthHz())) continue;
            selected = scanIndex_; break;
        }
        scanIndex_ = selected >= 0 ? selected : fallback;
        if (scanIndex_ < 0) { setScanning(false); emit errorOccurred(uiText("扫描范围内的频点已全部排除")); return; }
        if (!tuneTo(config_.scan.startHz + scanIndex_ * config_.scan.stepHz)) { setScanning(false); return; }
        scanPolicy_.reset(scanClock_.elapsed());
        scanStatus_ = {"频段扫描 %1/%2 · %3", {QString::number(scanIndex_ + 1), QString::number(count), formatFrequency(tunedFrequency())}};
        emit scanningChanged(); return;
    }
    if (config_.bookmarks.empty()) { setScanning(false); return; }
    const int count = static_cast<int>(config_.bookmarks.size());
    for (int attempt = 0; attempt < count; ++attempt) {
        scanIndex_ = (scanIndex_ + 1) % count;
        const auto& item = config_.bookmarks[static_cast<std::size_t>(scanIndex_)];
        if (config_.scan.excludedHz.contains(std::llround(item.targetFrequency()))) continue;
        if (!freeTuning()) {
            const double width = std::clamp(item.bandwidth, std::min(minimumBandwidth(item.mode), sampleRate() * 0.4), maxBandwidthHz());
            const auto [low, high] = tuningRange(sampleRate(), width, item.mode);
            const double offset = item.targetFrequency() - centerFrequency();
            if (offset < low || offset > high) continue;
        }
        if (!applyActivePreset(item.targetFrequency(), item.mode, item.bandwidth)) {
            setScanning(false);
            return;
        }
        scanPolicy_.reset(scanClock_.elapsed());
        scanStatus_ = {"收藏扫描 %1/%2 · %3", {QString::number(scanIndex_ + 1), QString::number(count), qstr(item.name)}};
        emit scanningChanged();
        return;
    }
    setScanning(false);
    emit errorOccurred(uiText("当前 IQ 覆盖范围内没有可扫描的收藏频率"));
}
} // namespace sdrx
