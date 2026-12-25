#include "app/UiText.h"
#include "app/AppController.h"
#include "app/AppControllerUtils.h"
#include "ui/SpectrumItem.h"

#include <algorithm>
#include <QtConcurrentRun>
#include <cmath>

namespace sdrx {
using namespace controller_detail;

QStringList AppController::deviceNames() const { QStringList result; for (const auto& device : devices_) result << qstr(device.label); return result; }
QVariantList AppController::deviceSampleRates() const {
    std::vector<double> rates = deviceCapabilities_.sampleRates;
    // A continuous-range device has no discrete list. Offer common values
    // inside its advertised ranges, while the custom field accepts any valid rate.
    for (double rate : {240000.0, 480000.0, 960000.0, 1024000.0, 2048000.0, 2400000.0,
                        2560000.0, 3200000.0, 6000000.0, 10000000.0, 20000000.0, 30720000.0, 61440000.0})
        if (!deviceCapabilities_.known || deviceCapabilities_.supportsSampleRate(rate)) rates.push_back(rate);
    if (!deviceCapabilities_.known || deviceCapabilities_.supportsSampleRate(requestedSampleRate())) rates.push_back(requestedSampleRate());
    std::sort(rates.begin(), rates.end());
    rates.erase(std::unique(rates.begin(), rates.end()), rates.end());
    QVariantList result;
    for (double rate : rates) if (rate >= 24000.0 && rate <= kMaxSourceSampleRate) result << rate;
    return result;
}
AppController::DeviceScan AppController::discover(const QString& driver,const QString& remote,
                                                 const std::string& args,unsigned channel,bool probe) {
    DeviceScan scan;
    const auto filter=(driver.isEmpty() ? remote : QStringLiteral("driver=")+driver).toStdString();
    scan.found=SoapySource::enumerate(&scan.error,filter);
    if (!driver.isEmpty()) std::erase_if(scan.found,[&](const auto& d) {
        return qstr(d.driver).compare(driver,Qt::CaseInsensitive)!=0;
    });
    if (probe) {
        const auto target=args.empty() && !scan.found.empty() ? scan.found.front().args : args;
        scan.probed=true;
        if (!target.empty()) scan.caps=SoapySource::queryCapabilities(target,&scan.capError,channel);
    }
    return scan;
}
void AppController::refreshDevices() {
    const auto request=++deviceRequest_;
    if (deviceRefreshing_) return; // coalesce multiple UI clicks into the last request
    const auto driver=soapyDriverFilter(),remote=remoteFilter();
    const auto args=config_.source.device_args;
    const auto channel=config_.source.frontend.channel;
    const auto generation=engineGeneration_;
    const bool probe=!(sourceIndex()==2 && engine_);
    auto watcher=new QFutureWatcher<DeviceScan>(this);
    connect(watcher,&QFutureWatcher<DeviceScan>::finished,this,[=,this]{
        watcher->deleteLater();
        deviceRefreshing_=false;
        if (request!=deviceRequest_) {refreshDevices();return;}
        if (generation==engineGeneration_ && driver==soapyDriverFilter() && remote==remoteFilter()
            && args==config_.source.device_args && channel==config_.source.frontend.channel) {
            applyDeviceScan(watcher->result());
            if (sourceIndex()==2 && !running_ && !engine_ && deviceIndex_>=0) rebuildSource();
        }
        emit devicesChanged();
    });
    deviceRefreshing_=true;emit devicesChanged();
    watcher->setFuture(QtConcurrent::run([=]{return discover(driver,remote,args,channel,probe);}));
}
void AppController::enumerateDevices() {
    applyDeviceScan(discover(soapyDriverFilter(),remoteFilter(),config_.source.device_args,
        config_.source.frontend.channel,!(sourceIndex()==2 && engine_)));
}
void AppController::applyDeviceScan(DeviceScan scan) {
    const auto driver=soapyDriverFilter();
    devices_=std::move(scan.found);
    const auto& error=scan.error;
    deviceIndex_ = -1;
    for (int i = 0; i < static_cast<int>(devices_.size()); ++i)
        if (devices_[static_cast<std::size_t>(i)].args == config_.source.device_args) deviceIndex_ = i;
    const bool firstSelection = deviceIndex_ < 0 && !devices_.empty() && config_.source.device_args.empty();
    if (firstSelection) {
        deviceIndex_ = 0;
        config_.source.device_args = devices_.front().args;
        config_.source.bias_tee = false;
    }
    if (!error.empty()) deviceStatus_ = error.c_str();
    else if (!devices_.empty()) deviceStatus_ = {"发现 %1 个设备", {QString::number(devices_.size())}};
    else if (!driver.isEmpty()) deviceStatus_ = {"未发现此设备 · 请安装 %1 的 SoapySDR 模块并检查 USB", {driver}};
    else deviceStatus_ = remoteAddress_.isEmpty() ? "未发现设备 · 请检查设备与 SoapySDR 驱动" : "未发现远程设备 · 请检查地址、服务及 SoapyRemote 模块";
    if (scan.probed) {
        deviceCapabilities_=std::move(scan.caps);
        if (!scan.capError.empty()) deviceStatus_={"设备能力查询失败：%1",{uiText(scan.capError.c_str())}};
        if (firstSelection) fitSelectedDevice();
    }
}
QString AppController::remoteFilter() const {
    return remoteAddress_.isEmpty() ? QString{} : QStringLiteral("driver=remote,remote=") + remoteAddress_;
}
void AppController::refreshDeviceCapabilities() {
    deviceCapabilities_ = {};
    if (config_.source.device_args.empty()) return;
    std::string error;
    deviceCapabilities_ = SoapySource::queryCapabilities(config_.source.device_args, &error, config_.source.frontend.channel);
    if (!error.empty()) deviceStatus_ = {"设备能力查询失败：%1", {uiText(error.c_str())}};
}
void AppController::resetDeviceControls() {
    // A new device starts with its own front-end defaults. In particular,
    // selecting another serial number must never carry over Bias-T power.
    auto& source = config_.source;
    source.frontend = {};
    source.bias_tee = false;
    source.bitpack = false;
    source.decimation = 1;
    source.airspy = {};
    source.rtl_agc = false;
    source.offset_tuning = false;
    source.direct_sampling = 0;
    source.hardware_agc = false;
    source.device_ppm = 0;
    source.device_gain = 20;
    source.frequency_shift_enabled = false;
    source.frequency_shift_hz = 0;
}

void AppController::prepareSelectedDevice(bool resetControls) {
    if (resetControls) resetDeviceControls();
    refreshDeviceCapabilities();
    fitSelectedDevice();
}
void AppController::fitSelectedDevice() {
    if (deviceGainSupported())
        config_.source.device_gain = std::clamp(deviceGain(), deviceGainMin(), deviceGainMax());
    const auto& modes = deviceCapabilities_.directSamplingModes;
    if (!modes.empty() && std::find(modes.begin(), modes.end(), config_.source.direct_sampling) == modes.end())
        config_.source.direct_sampling = modes.front();
    fitDeviceTuning();
}

void AppController::fitDeviceTuning() {
    if (!deviceCapabilities_.known || sourceIndex() != 2) return;
    const auto& capabilities = deviceCapabilities_;
    const auto presets = deviceSampleRates();
    if (!capabilities.supportsSampleRate(requestedSampleRate())) {
        const double preferred = capabilities.initialSampleRate;
        if (preferred >= 24000.0 && capabilities.supportsSampleRate(preferred))
            config_.source.soapy_sample_rate = preferred;
        else if (!presets.isEmpty()) config_.source.soapy_sample_rate = presets.front().toDouble();
    }
    const auto& source = config_.source;
    const bool spyVerter = source.type == "airspy" && source.airspy.spyVerter;
    const double shift = spyVerter ? source.airspy.displayShift()
        : source.frequency_shift_enabled ? source.frequency_shift_hz : 0.0;
    const double minRf = spyVerter ? kSpyVerterMinRf : 1.0;
    const double maxRf = spyVerter ? kSpyVerterMaxRf : 9999999999.0;
    if (requestedSampleRate() / source.decimation < 24000.0) config_.source.decimation = 1;
    const auto fits = [&](double hz) {
        return hz + shift >= minRf && hz + shift <= maxRf && capabilities.supportsFrequency(hz);
    };
    if (fits(centerFrequency() - shift)) return;
    if (fits(capabilities.initialFrequency)) {
        config_.source.center_frequency = capabilities.initialFrequency + shift;
        return;
    }
    for (const auto& range : capabilities.frequencyRanges) {
        const double candidate = std::max(range.minimum, minRf - shift);
        if (candidate <= range.maximum && fits(candidate)) {
            config_.source.center_frequency = candidate + shift;
            break;
        }
    }
}
bool AppController::applyDeviceArguments(const QString& arguments) {
    const QString value = arguments.trimmed();
    if (value.isEmpty() || value.size() > 4096 || value.contains('\n') || value.contains('\r')) {
        emit errorOccurred(uiText("请输入有效 SoapySDR 设备参数，例如 driver=remote,remote=tcp://192.168.1.20:55132")); return false;
    }
    if (!soapyDriverFilter().isEmpty()) { emit errorOccurred(uiText("请在当前设备面板中选择匹配的设备")); return false; }
    if (sourceIndex() == 2 && running_) { emit errorOccurred(uiText("请停止接收后再切换硬件")); return false; }
    if (value == deviceArguments()) {
        if (sourceIndex() == 2 && !engine_) rebuildSource();
        return sourceIndex() != 2 || engine_ != nullptr;
    }
    if (sourceIndex() == 2) destroyEngine();
    config_.source.device_args = value.toStdString();
    prepareSelectedDevice();
    deviceIndex_ = -1;
    for (int i = 0; i < static_cast<int>(devices_.size()); ++i)
        if (devices_[static_cast<std::size_t>(i)].args == config_.source.device_args) deviceIndex_ = i;
    if (sourceIndex() == 2) rebuildSource(); else scheduleSave();
    emit devicesChanged();
    return sourceIndex() != 2 || engine_ != nullptr;
}
void AppController::setDeviceIndex(int index) {
    if (index < 0 || index >= static_cast<int>(devices_.size()) || index == deviceIndex_) return;
    if (sourceIndex() == 2 && running_) { emit errorOccurred(uiText("请停止接收后再切换硬件")); return; }
    if (sourceIndex() == 2) destroyEngine();
    deviceIndex_ = index; config_.source.device_args = devices_[static_cast<std::size_t>(index)].args;
    prepareSelectedDevice();
    if (sourceIndex() == 2) rebuildSource(); else scheduleSave();
    emit devicesChanged();
}
void AppController::reportSourceFailure() {
    if (!engine_) return;
    const QString detail=uiSourceError(engine_->lastError().c_str());
    lastReportedEngineError_=detail;
    if (const auto* hw=dynamic_cast<const SoapySource*>(&engine_->source()); hw && !hw->isOpen()) {
        // Keep the last verified profile for a later reopen. Never present it as a live readback.
        sourceOpenError_=detail;
        engine_->stop();
        running_=false; reconnectWanted_=false; retryTimer_.stop();
        emit runningChanged(); emit devicesChanged(); emit statsChanged();
    }
    emit errorOccurred(detail);
}
std::string AppController::gainBandKey(double hz) const {
    if (!config_.source.remember_band_gain || sourceIndex() != 2 || hardwareAgc() || config_.source.device_args.empty()) return {};
    double start = 0, width = std::numeric_limits<double>::infinity();
    for (const auto& entry : spectrumBandLabels()) {
        const auto band = entry.toMap();
        const double lo = band["start"].toDouble(), hi = band["end"].toDouble();
        if (lo <= hz && hz < hi && hi-lo < width) { start = lo; width = hi-lo; }
    }
    if (!std::isfinite(width)) return {};
    return config_.source.type + "/" + config_.source.device_args + "/" + std::to_string(qRound64(start)) + "-" + std::to_string(qRound64(start+width));
}
void AppController::rememberBandGain() {
    const auto key = gainBandKey();
    auto& gains = config_.source.bandGains;
    if (!key.empty() && (gains.size() < 1024 || gains.contains(key))) gains[key] = deviceGain();
}
void AppController::restoreBandGain() {
    auto it = config_.source.bandGains.find(gainBandKey());
    if (!engine_ || it == config_.source.bandGains.end() || !deviceGainSupported()) return;
    const double gain = std::clamp(it->second, deviceGainMin(), deviceGainMax());
    if (!engine_->setGain(gain)) { reportSourceFailure(); return; }
    requestedGainDb_=gain;
    config_.source.device_gain = gain; config_.source.frontend.gainStages.clear();
    readBackDeviceSettings(); emit devicesChanged();
}
void AppController::setDeviceGain(double value) {
    if (!std::isfinite(value)) return;
    if (deviceCapabilities_.known && deviceCapabilities_.gainSupported) value = std::clamp(value, deviceGainMin(), deviceGainMax());
    if (sourceIndex() == 2 && engine_ && !engine_->setGain(value)) { reportSourceFailure(); return; }
    requestedGainDb_=value;
    config_.source.device_gain = value;
    config_.source.frontend.gainStages.clear();
    readBackDeviceSettings(); rememberBandGain(); emit devicesChanged(); scheduleSave();
}
void AppController::setDevicePpm(double value) {
    if (!std::isfinite(value)) return; value = std::clamp(value, -1000.0, 1000.0);
    if (sourceIndex() == 3) {
        if (value != std::round(value) || value < -200 || value > 200 || !engine_ || !engine_->setFrequencyCorrection(value)) {
            emit errorOccurred(uiText("RTL-TCP 频率校正须为 −200 至 200 的整数")); return;
        }
        config_.source.rtlTcp.ppm = int(value); emit devicesChanged(); scheduleSave(); return;
    }
    if (sourceIndex() == 2 && engine_ && !engine_->setFrequencyCorrection(value)) { reportSourceFailure(); return; }
    requestedPpm_=value;
    config_.source.device_ppm = value; readBackDeviceSettings(); emit devicesChanged(); scheduleSave();
}
void AppController::setHardwareAgc(bool value) {
    if (sourceIndex() == 2 && engine_ && !engine_->setAutomaticGain(value)) { reportSourceFailure(); return; }
    config_.source.hardware_agc = value; readBackDeviceSettings(); emit devicesChanged(); scheduleSave();
}
namespace {
QVariantList bufferChoices(const RxBufferField& field, int selected, int automatic, bool count) {
    if (field.key.empty()) return {};
    auto values = field.choices;
    if (values.empty()) {
        values = {field.minimum, field.maximum};
        if (count) {
            for (int n : {2, 4, 8, 12, 15, 16, 24, 32, 48, 64}) values.push_back(field.nearest(n));
        } else {
            for (int n = 1024; n <= 1048576; n *= 2) values.push_back(field.nearest(n));
        }
    }
    for (int n : {selected, automatic, field.driverDefault})
        if (n && field.accepts(n)) values.push_back(n);
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    QVariantList result{0};
    for (int n : values) result.append(n);
    return result;
}
}

bool AppController::setRxBuffer(const QString& field, int value) {
    const auto& buffers = deviceCapabilities_.buffers;
    const auto key = deviceCapabilities_.bufferProfile;
    if (sourceIndex() != 2 || running_ || deviceRefreshing_ || !buffers.available() || key.empty()) return false;
    auto next = buffers.request;
    if (field == "mode" && value >= 0 && value <= 2) {
        if (next.mode == RxBufferMode::Automatic && value == int(RxBufferMode::Manual) && !next.size)
            next.size = buffers.size;
        next.mode = RxBufferMode(value);
        if (!buffers.accepts(next) && next.mode == RxBufferMode::Manual) next = {RxBufferMode::Manual};
    } else if (next.mode == RxBufferMode::Manual && field == "size") next.size = value;
    else if (next.mode == RxBufferMode::Manual && field == "count") next.count = value;
    else return false;
    if (!buffers.accepts(next)) {
        emit errorOccurred(uiText("接收缓冲参数超出驱动支持范围"));
        return false;
    }
    if (next == buffers.request && !buffers.fallback && engine_) return true;
    auto& profiles = config_.source.rxBuffers;
    if (profiles.size() >= 256 && !profiles.contains(key)) {
        emit errorOccurred(uiText("已达到设备缓冲配置数量上限"));
        return false;
    }
    auto previous = profiles.extract(key);
    profiles.emplace(key, next);
    createEngine();
    const bool applied = engine_ && deviceCapabilities_.bufferProfile == key &&
                         deviceCapabilities_.buffers.request == next && !deviceCapabilities_.buffers.fallback;
    if (!applied) {
        profiles.erase(key);
        if (previous) profiles.insert(std::move(previous));
        createEngine();
        emit errorOccurred(uiText("驱动未接受接收缓冲设置，已恢复原配置"));
    } else scheduleSave();
    refreshStats();
    emit devicesChanged();
    return applied;
}

QVariantMap AppController::devicePanel() const {
    const auto& caps = deviceCapabilities_;
    QStringList clocks,times,antennas;
    for (const auto& name:caps.clockSources) clocks << qstr(name);
    for (const auto& name:caps.timeSources) times << qstr(name);
    for (const auto& name : caps.antennas) antennas.append(qstr(name));
    QVariantList bandwidths;
    for (const auto value : caps.bandwidths) bandwidths.append(value);
    QVariantList gains;
    for (const auto& stage : caps.gainStages) {
        const auto value = deviceFrontend_.gainStages.find(stage.name);
        if (value == deviceFrontend_.gainStages.end()) continue;
        QVariantList steps;
        for (const auto db : stage.steps) steps.append(db);
        gains.append(QVariantMap{{"name", qstr(stage.name)}, {"min", stage.range.minimum}, {"steps", steps},
            {"max", stage.range.maximum}, {"step", stage.range.step}, {"value", value->second}});
    }
    QVariantList samplingModes;
    for (const auto mode : caps.directSamplingModes) samplingModes.append(mode);
    const auto hasCustomValue = [](const auto& ranges) {
        return std::any_of(ranges.begin(), ranges.end(), [](const auto& range) { return range.maximum > range.minimum; });
    };
    const auto& b = caps.buffers;
    const auto rate = engine_ ? sampleRate() * config_.source.decimation : requestedSampleRate();
    const QVariantMap bufferPanel{
        {"available", b.available() && !caps.bufferProfile.empty()}, {"autoSupported", b.automatic()},
        {"mode", int(b.request.mode)}, {"size", b.size}, {"count", b.depth}, {"bytes", b.bytes},
        {"sizes", bufferChoices(b.length, b.request.size, b.autoSize(rate), false)},
        {"counts", bufferChoices(b.count, b.request.count, 0, true)},
        {"manualSize", b.request.size}, {"manualCount", b.request.count},
        {"intervalMs", b.intervalMs}, {"fallback", b.fallback}};
    return {{"isOpen", sourceIndex() == 2 && engine_ != nullptr}, {"known", caps.known},
        {"buffers", bufferPanel},
        {"rxChannels",int(caps.channelCount)}, {"rxChannel",int(config_.source.frontend.channel)},
        {"referenceChannel",config_.source.frontend.referenceChannel},{"ppsEpoch",caps.ppsEpoch},
        {"clocks",clocks}, {"times",times}, {"clock",qstr(caps.currentClock)}, {"time",qstr(caps.currentTime)},
        {"trackingSupported",caps.trackingSupported},{"hdrSupported",caps.hdrSupported},
        {"tracking",deviceFrontend_.trackingFilter},{"hdr",deviceFrontend_.hdr},
        {"driver", qstr(caps.driverKey)}, {"hardware", qstr(caps.hardwareKey)},
        {"bitpackSupported", caps.bitpackSupported}, {"bitpack", config_.source.bitpack},
        {"decimation", static_cast<int>(config_.source.decimation)},
        {"airspyGainPresets", caps.airspyGainPresets},
        {"airspyGainMode", static_cast<int>(config_.source.airspy.gainMode)},
        {"airspyGainIndex", config_.source.airspy.gainIndex},
        {"spyVerter", config_.source.airspy.spyVerter}, {"spyVerterPpm", config_.source.airspy.spyVerterPpm},
        {"customRate", (caps.sampleRates.empty() && caps.sampleRateRanges.empty()) || hasCustomValue(caps.sampleRateRanges)},
        {"antennas", antennas}, {"antenna", qstr(deviceFrontend_.antenna)},
        {"bandwidths", bandwidths}, {"bandwidth", deviceFrontend_.bandwidthHz},
        {"requestedBandwidth", config_.source.frontend.bandwidthHz},
        {"customBandwidth", hasCustomValue(caps.bandwidthRanges)},
        {"gainStages", gains}, {"samplingModes", samplingModes}};
}

bool AppController::finishDeviceChange(bool accepted) {
    if (!accepted) {
        const QString error = engine_ ? uiText(engine_->lastError().c_str()) : uiText("请先选择可用的设备");
        lastReportedEngineError_ = error;
        emit errorOccurred(error);
        return false;
    }
    readBackDeviceSettings();
    const double actualCenter = engine_->sourceInfo().centerFrequency;
    if (actualCenter != config_.source.center_frequency) {
        config_.source.center_frequency = actualCenter;
        applyDemodParams();
        emit tuningChanged();
    }
    if (spectrumItem_) spectrumItem_->clearHistory();
    emit devicesChanged();
    scheduleSave();
    return true;
}

bool AppController::setHardwareInput(const QString& key,const QVariant& value) {
    if (sourceIndex()!=2 || running_) return false;
    auto& frontend=config_.source.frontend;
    const auto before=frontend;
    const auto& caps=deviceCapabilities_;
    if (key=="ppsEpoch") {
        bool ok=false; const auto ns=value.toString().toLongLong(&ok);
        if (!ok || !engine_ || !caps.ppsEpoch || !engine_->setNextPps(ns)) { emit errorOccurred(uiText("PPS 设时失败")); return false; } return true;
    }
    if (key=="channel") {
        bool ok=false; const unsigned ch=value.toUInt(&ok);
        if (!ok || ch>=caps.channelCount) return false;
        frontend.channel=ch; frontend.referenceChannel=-1; frontend.antenna.clear(); frontend.gainStages.clear(); frontend.bandwidthHz=-1;
    } else if (key=="referenceChannel") {
        bool ok=false; const auto ch=value.toInt(&ok);
        if(!ok || ch< -1 || (ch>=0 && (size_t(ch)>=caps.channelCount || unsigned(ch)==frontend.channel))) return false;
        frontend.referenceChannel=ch;
    } else if (key=="clock" || key=="time") {
        const auto s=value.toString().toStdString();
        const auto& choices=key=="clock" ? caps.clockSources : caps.timeSources;
        if (std::find(choices.begin(),choices.end(),s)==choices.end()) return false;
        (key=="clock" ? frontend.clockSource : frontend.timeSource)=s;
    } else if (key=="tracking_filter" && caps.trackingSupported) frontend.trackingFilter=value.toBool();
    else if (key=="hdr" && caps.hdrSupported) frontend.hdr=value.toBool();
    else return false;
    createEngine();
    if (!engine_) { frontend=before; createEngine(); return false; }
    scheduleSave(); emit devicesChanged(); return true;
}
bool AppController::applyDeviceAntenna(const QString& name) {
    if (sourceIndex() != 2 || !engine_) return finishDeviceChange(false);
    if (!engine_->setDeviceAntenna(name.toStdString())) return finishDeviceChange(false);
    config_.source.frontend.antenna = name.toStdString();
    return finishDeviceChange(true);
}

bool AppController::applyDeviceBandwidth(const QString& value) {
    double hz = 0.0;
    if (!tryParseSampleRate(value, hz)) {
        emit errorOccurred(uiText("硬件带宽格式无效，可输入 200 kHz 或 200000"));
        return false;
    }
    if (sourceIndex() != 2 || !engine_) return finishDeviceChange(false);
    if (!engine_->setDeviceBandwidth(hz)) return finishDeviceChange(false);
    config_.source.frontend.bandwidthHz = hz;
    return finishDeviceChange(true);
}

bool AppController::applyDeviceGainStage(const QString& name, double db) {
    if (sourceIndex() != 2 || !engine_) return finishDeviceChange(false);
    if (!engine_->setDeviceGainStage(name.toStdString(), db)) { reportSourceFailure(); return false; }
    finishDeviceChange(true);
    config_.source.frontend.gainStages = deviceFrontend_.gainStages;
    requestedGainDb_ = deviceGain();
    return true;
}

void AppController::readBackDeviceSettings() {
    if (!engine_ || sourceIndex() != 2) return;
    if (const auto settings = engine_->deviceSettings()) {
        deviceFrontend_ = settings->frontend;
        config_.source.device_gain = settings->gain;
        config_.source.device_ppm = settings->frequencyCorrection;
        config_.source.hardware_agc = settings->automaticGain;
        config_.source.direct_sampling = settings->directSampling;
        config_.source.rtl_agc = settings->rtlAgc;
        config_.source.offset_tuning = settings->offsetTuning;
        config_.source.bias_tee = settings->biasTee;
    }
}
} // namespace sdrx
