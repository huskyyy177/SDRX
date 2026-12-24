#include "app/UiText.h"
#include "app/AppController.h"
#include "app/AppControllerUtils.h"
#include "audio/AudioIqSource.h"
#include "core/NetworkIqSource.h"
#include "core/SourceCatalog.h"
#include "ui/SpectrumItem.h"

#include <QHostAddress>
#include <QRegularExpression>
#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <type_traits>

namespace sdrx {
using namespace controller_detail;
namespace {

AudioIqKind audioKind(int backend) {
    if (backend == 8) return AudioIqKind::FuncubePro;
    if (backend == 9) return AudioIqKind::FuncubePlus;
    return AudioIqKind::SoundCard;
}

template<class Config>
auto& audioOptions(Config& source, AudioIqKind kind) {
    if (kind == AudioIqKind::FuncubePro) return source.funcube;
    if (kind == AudioIqKind::FuncubePlus) return source.funcubePlus;
    return source.audioIq;
}

bool validServerHost(const QString& host) {
    static const QRegularExpression hostname(R"(^[A-Za-z0-9_](?:[A-Za-z0-9._-]*[A-Za-z0-9.]|)$)");
    return !host.isEmpty() && host.size() <= 253 && (QHostAddress().setAddress(host) || hostname.match(host).hasMatch());
}

QVariantList integerOptions(const std::vector<int>& values) {
    QVariantList options;
    for (int value : values) options.append(value);
    return options;
}
} // namespace

QStringList AppController::sourceModes() const {
    QStringList labels;
    for (const auto& choice : kSourceChoices) labels.append(uiText(choice.label));
    return labels;
}

int AppController::sourceIndex() const {
    const auto* choice = findSourceChoice(config_.source.type);
    return choice ? choice->backend : 0;
}

int AppController::sourceChoiceIndex() const {
    const auto* choice = findSourceChoice(config_.source.type);
    return choice ? static_cast<int>(choice - kSourceChoices) : 0;
}

QString AppController::sourceId() const {
    const auto* choice = findSourceChoice(config_.source.type);
    return choice ? QString::fromUtf8(choice->id.data(), static_cast<qsizetype>(choice->id.size())) : QStringLiteral("demo");
}

QString AppController::soapyDriverFilter() const {
    const auto* choice = findSourceChoice(config_.source.type);
    return choice && choice->backend == 2 ? QString::fromLatin1(choice->driver) : QString{};
}

void AppController::setSourceIndex(int index) {
    // Existing scripts select a backend with this API. The named selector uses
    // source IDs so choosing a second device family on Soapy is still a change.
    if (sourceIndex() == index) return;
    for (const auto& choice : kSourceChoices) {
        if (choice.backend == index) { selectSourceType(choice.id); return; }
    }
}

void AppController::selectSource(int index) {
    if (index >= 0 && index < static_cast<int>(std::size(kSourceChoices))) selectSourceType(kSourceChoices[index].id);
}

void AppController::rememberSourceCenter() {
    const auto* current = findSourceChoice(config_.source.type);
    if (!current) return;
    if (current->backend == 1) config_.source.raw_center_frequency = centerFrequency();
    else config_.source.centers[std::string(current->id)] = centerFrequency();
}

void AppController::selectSourceType(std::string_view id) {
    const auto* selected = findSourceChoice(id);
    if (!selected || selected == findSourceChoice(config_.source.type)) return;
    if (selected->backend==2 && txBusy_ && ptt_!=Ptt::Idle) {
        releasePtt(); emit errorOccurred(uiText("正在关闭发射设备，请在停发后切换接收设备")); return;
    }
    cancelDailyForSourceChange();
    releasePtt();
    const bool resumePlayback = running_ && selected->backend < 2;
    rememberSourceCenter();
    setScanning(false);
    destroyEngine();
    auto& source = config_.source;
    source.type = selected->backend == 1 ? source.file_type : std::string(selected->id);
    if (selected->backend == 1) {
        source.center_frequency = source.raw_center_frequency;
    } else {
        const auto previous = source.centers.find(source.type);
        source.center_frequency = previous == source.centers.end() ? selected->defaultCenter : previous->second;
    }
    if (selected->backend == 2 && source.soapyProfile != source.type) {
        auto& current = static_cast<SoapyProfileConfig&>(source);
        source.soapyProfiles[source.soapyProfile] = current;
        const auto settings = source.soapyProfiles.find(source.type);
        current = settings != source.soapyProfiles.end() ? settings->second : SoapyProfileConfig{};
        current.bias_tee = false;
        source.soapyProfile = source.type;
    }
    frontendInputs_.clear();
    frontendDetail_.clear();
    aorCapabilities_ = {};
    if (selected->backend == 2) enumerateDevices();
    createEngine();
    if (selected->backend == 6 || selected->backend == 8 || selected->backend == 9) refreshFrontend();
    if (resumePlayback) start();
    refreshStats();
    emit frontendChanged();
    scheduleSave();
}

std::unique_ptr<ISampleSource> AppController::createFrontendSource() {
    const auto& source = config_.source;
    switch (sourceIndex()) {
    case 4: return std::make_unique<NetworkIqSource>(source.spyServer, centerFrequency());
    case 5: return std::make_unique<NetworkIqSource>(source.rfspace, centerFrequency());
    case 10: return std::make_unique<radio::RadioInput>(radio::Input::Kiwi,source.kiwi,centerFrequency());
    case 11: return std::make_unique<radio::RadioInput>(radio::Input::Udp,source.udp,centerFrequency());
    case 12: return std::make_unique<radio::RadioInput>(radio::Input::Remote,source.remoteIq,centerFrequency());
    case 7: return std::make_unique<AorIqSource>(source.aorIq, centerFrequency());
    default:
        const auto kind = audioKind(sourceIndex());
        return std::make_unique<AudioIqSource>(kind, audioOptions(source, kind), centerFrequency());
    }
}

QVariantMap AppController::frontendOptions() const {
    const auto& source = config_.source;
    switch (sourceIndex()) {
    case 10: case 11: case 12: {
        const auto& net=sourceIndex()==10 ? source.kiwi : sourceIndex()==11 ? source.udp : source.remoteIq;
        return {{"host",qstr(net.host)},{"port",net.port},{"rate",net.rate}};
    }
    case 4: {
        const auto& spy = source.spyServer;
        return {{"host", qstr(spy.host)}, {"port", spy.port}, {"decimation", spy.decimation},
                {"format", spy.format}, {"gain", spy.gainIndex}};
    }
    case 5: {
        const auto& rf = source.rfspace;
        return {{"host", qstr(rf.host)}, {"port", rf.port}, {"rate", rf.sampleRate},
                {"bits", rf.bits}, {"attenuation", rf.attenuationDb}, {"frequencyShiftHz", rf.frequencyShiftHz},
                {"minRate", kRfspaceMinRate}, {"maxRate", kRfspaceMaxRate16}, {"maxRate24", kRfspaceMaxRate24}};
    }
    case 6: case 8: case 9: {
        const auto& audio = audioOptions(source, audioKind(sourceIndex()));
        return {{"inputs", frontendInputs_}, {"inputId", qstr(audio.inputId)}, {"rate", audio.sampleRate},
                {"swap", audio.swapIq}, {"ppm", audio.ppm}, {"lna", audio.lna}, {"mixer", audio.mixer},
                {"ifGain", audio.ifGain}, {"biasTee", audio.biasTee}, {"detail", frontendDetail_}};
    }
    case 7: {
        const auto& aor = source.aorIq;
        return {{"serialPort", aor.serialPort}, {"rate", aor.sampleRate}, {"antenna", aor.antenna},
                {"attenuator", aor.attenuator}, {"frequencyShiftHz", aor.frequencyShiftHz},
                {"detail", frontendDetail_}, {"model", qstr(aorCapabilities_.model)},
                {"rates", integerOptions(aorCapabilities_.sampleRates)}, {"antennas", integerOptions(aorCapabilities_.antennas)},
                {"attenuators", integerOptions(aorCapabilities_.attenuators)}};
    }
    default: return {};
    }
}

QVariantMap AppController::frontendStatus() const {
    QVariantMap result{{"rate", sampleRate()}, {"connected", receiveReady()},
                       {"error", uiText(lastStats_.error.c_str())}, {"canTune", false}};
    if (engine_) {
        const auto tune=engine_->source().tuneStatus();
        result.insert("tuneState",qstr(tune.state()));result.insert("roundTripMs",tune.roundTripMs);
        result.insert("settleMs",tune.settleMs);result.insert("tuneDiscarded",qulonglong(tune.discarded));
        result.insert("unknownPackets",qulonglong(tune.unknownPackets));result.insert("restarts",qulonglong(tune.restarts));
        if (const auto* connection = dynamic_cast<const NetworkIqSource*>(&engine_->source())) {
            const auto status = connection->status();
            result.insert("model", qstr(status.device));
            result.insert("canTune", status.canTune);
            result.insert("actualFormat", status.format);
            result.insert("decimation", status.decimation);
            result.insert("minDecimation", status.minDecimation);
            result.insert("maxDecimation", status.maxDecimation);
            result.insert("maxGain", status.maxGainIndex);
            result.insert("lostPackets", static_cast<qulonglong>(status.lostPackets));
            const auto total = status.lostPackets + status.acceptedPackets;
            result.insert("packetLossPercent", status.hasSequence && total > 1 ? 100.*status.lostPackets/double(total) : -1.);
        }
    }
    return result;
}

void AppController::refreshFrontend() {
    if (running_) return;
    frontendDetail_.clear();
    if (sourceIndex() == 7) {
        std::string error;
        aorCapabilities_ = AorIqSource::probe(config_.source.aorIq.serialPort, &error);
        frontendDetail_ = uiText(error.c_str());
    } else if (sourceIndex() == 6 || sourceIndex() == 8 || sourceIndex() == 9) {
        frontendInputs_.clear();
        for (const auto& input : AudioIqSource::enumerate(audioKind(sourceIndex())))
            frontendInputs_.append(QVariantMap{{"id", qstr(input.id)}, {"label", qstr(input.label)}});
        if (frontendInputs_.isEmpty()) frontendDetail_ = uiText("未发现匹配的声卡输入");
    }
    emit frontendChanged();
}

bool AppController::setFrontendOption(const QString& key, const QVariant& value) {
    if (running_) { emit errorOccurred(uiText("请停止接收后修改信号源配置")); return false; }
    const auto invalid = [&] { emit errorOccurred(uiText("信号源参数无效：%1").arg(key)); return false; };
    bool ok = false;
    const auto number = value.toDouble(&ok);
    const auto integer = [&](int minimum, int maximum) {
        return ok && std::isfinite(number) && number >= minimum && number <= maximum && std::floor(number) == number;
    };
    const auto n = integer(-100000000, 100000000) ? static_cast<int>(number) : 0;
    const bool flag = value.typeId() == QMetaType::Bool;
    if (sourceIndex()>=10) {
        auto& net=sourceIndex()==10 ? config_.source.kiwi : sourceIndex()==11 ? config_.source.udp : config_.source.remoteIq;
        auto host=value.toString().trimmed();
        if (key=="host" && (sourceIndex()==10 ? validServerHost(host) : QHostAddress().setAddress(host))) net.host=host.toStdString();
        else if (key=="port" && integer(1,65535)) net.port=n;
        else if (key=="rate" && sourceIndex()==11 && integer(24000,8000000)) net.rate=n;
        else return invalid();
    } else if (key == "frequencyShiftHz") {
        if ((sourceIndex() != 5 && sourceIndex() != 7) || !integer(-kMaxConverterShiftHz, kMaxConverterShiftHz))
            return invalid();
        auto& source = config_.source;
        auto& shift = sourceIndex() == 5 ? source.rfspace.frequencyShiftHz : source.aorIq.frequencyShiftHz;
        const double radioHz = centerFrequency() - shift;
        const double displayHz = radioHz + number;
        if (!validReceiveFrequency(radioHz) || !validReceiveFrequency(displayHz)) {
            emit errorOccurred(uiText("变频器偏移使当前中心频率超出范围，请先调整中心频率"));
            return false;
        }
        if (shift == static_cast<int>(number)) return true;
        shift = static_cast<int>(number);
        source.center_frequency = displayHz;
    } else if (key == "host" || key == "port") {
        if (sourceIndex() != 4 && sourceIndex() != 5) return invalid();
        auto& spy = config_.source.spyServer;
        auto& rf = config_.source.rfspace;
        if (key == "host") {
            auto host = value.toString().trimmed();
            if (host.startsWith('[') && host.endsWith(']')) host = host.mid(1, host.size() - 2);
            if (!validServerHost(host)) return invalid();
            (sourceIndex() == 4 ? spy.host : rf.host) = host.toStdString();
        } else {
            if (!integer(1, 65535)) return invalid();
            (sourceIndex() == 4 ? spy.port : rf.port) = n;
        }
    } else if (sourceIndex() == 4) {
        auto& spy = config_.source.spyServer;
        if (key == "decimation" && integer(-1, 16)) spy.decimation = n;
        else if (key == "format" && integer(1, 4)) spy.format = n;
        else if (key == "gain" && integer(-1, 65535)) spy.gainIndex = n;
        else return invalid();
    } else if (sourceIndex() == 5) {
        auto& rf = config_.source.rfspace;
        if (key == "rate" && integer(kRfspaceMinRate, kRfspaceMaxRate16)) {
            rf.sampleRate = n;
            normalizeRfspaceFormat(rf);
        } else if (key == "bits" && integer(16, 24) && validRfspaceFormat(rf.sampleRate, n)) rf.bits = n;
        else if (key == "attenuation" && integer(-30, 0) && validRfspaceAttenuation(n)) rf.attenuationDb = n;
        else return invalid();
    } else if (sourceIndex() == 7) {
        auto& aor = config_.source.aorIq;
        const auto listed = [&](const std::vector<int>& items) { return std::find(items.begin(), items.end(), n) != items.end(); };
        if (key == "serialPort" && integer(0, 256)) {
            aor.serialPort = n;
            aorCapabilities_ = {};
            frontendDetail_.clear();
            aor.sampleRate = 0;
            aor.antenna = aor.attenuator = -1;
        } else if (key == "rate" && integer(0, 100000000) && (n == 0 || listed(aorCapabilities_.sampleRates))) aor.sampleRate = n;
        else if (key == "antenna" && integer(-1, 2) && (n == -1 || listed(aorCapabilities_.antennas))) aor.antenna = n;
        else if (key == "attenuator" && integer(-1, 4) && (n == -1 || listed(aorCapabilities_.attenuators))) aor.attenuator = n;
        else return invalid();
    } else if (sourceIndex() == 6 || sourceIndex() == 8 || sourceIndex() == 9) {
        const auto kind = audioKind(sourceIndex());
        auto& capture = audioOptions(config_.source, kind);
        if (key == "inputId") {
            const auto id = value.toString();
            const auto known = std::any_of(frontendInputs_.begin(), frontendInputs_.end(),
                [&](const auto& input) { return input.toMap().value("id").toString() == id; });
            if (!id.isEmpty() && !known) return invalid();
            if (id != qstr(capture.inputId)) capture.biasTee = false;
            capture.inputId = id.toStdString();
        } else if (key == "swap" && flag) capture.swapIq = value.toBool();
        else if (key == "rate" && kind == AudioIqKind::SoundCard && integer(44100, 192000) && validAudioIqRate(n)) capture.sampleRate = n;
        else if (key == "ppm" && kind != AudioIqKind::SoundCard && integer(-200, 200)) capture.ppm = n;
        else if (key == "mixer" && kind != AudioIqKind::SoundCard && flag) capture.mixer = value.toBool();
        else if (key == "lna" && ((kind == AudioIqKind::FuncubePro && integer(0, 14) && validFuncubeProGain(n))
                              || (kind == AudioIqKind::FuncubePlus && integer(0, 1)))) capture.lna = n;
        else if (key == "ifGain" && kind == AudioIqKind::FuncubePlus && integer(0, 59)) capture.ifGain = n;
        else if (key == "biasTee" && kind == AudioIqKind::FuncubePlus && flag) capture.biasTee = value.toBool();
        else return invalid();
    } else if (sourceId() == "airspy") {
        auto& source = config_.source;
        auto previous = static_cast<const SoapyProfileConfig&>(source);
        const double previousCenter = centerFrequency();
        const bool wasOpen = engine_ != nullptr;
        if (key == "decimation" && integer(1, 32) && std::has_single_bit(static_cast<unsigned>(n))
            && requestedSampleRate() / n >= 24000) source.decimation = static_cast<unsigned>(n);
        else if (key == "bitpack" && deviceCapabilities_.bitpackSupported && flag) source.bitpack = value.toBool();
        else if (key == "gainMode" && integer(0, 2) && (n == 0 || deviceCapabilities_.airspyGainPresets)) {
            source.airspy.gainMode = static_cast<AirspyGainMode>(n);
            if (source.airspy.gainMode != AirspyGainMode::Manual) source.hardware_agc = false;
        } else if (key == "gainIndex" && deviceCapabilities_.airspyGainPresets && integer(0, kAirspyMaxGainIndex)) {
            source.airspy.gainIndex = n;
        } else if (key == "spyVerter" && flag) {
            const bool enabled = value.toBool();
            if (enabled && !source.airspy.spyVerter && (centerFrequency() < kSpyVerterMinRf || centerFrequency() > kSpyVerterMaxRf))
                source.center_frequency = 7.2e6;
            if (!enabled && source.airspy.spyVerter)
                source.center_frequency = centerFrequency() - source.airspy.displayShift()
                    + (source.frequency_shift_enabled ? source.frequency_shift_hz : 0.0);
            source.airspy.spyVerter = enabled;
        } else if (key == "spyVerterPpm" && ok && std::isfinite(number) && std::abs(number) <= kSpyVerterMaxPpm) {
            source.airspy.spyVerterPpm = number;
        } else return invalid();
        fitDeviceTuning();
        createEngine();
        if (wasOpen && !engine_) {
            static_cast<SoapyProfileConfig&>(source) = std::move(previous);
            source.center_frequency = previousCenter;
            createEngine();
            refreshStats();
            return false;
        }
        refreshStats();
        scheduleSave();
        return true;
    } else return invalid();
    createEngine();
    refreshStats();
    emit frontendChanged();
    scheduleSave();
    return true;
}

void AppController::syncFrontendFormat(double previousRate, bool previouslyReady) {
    if (!engine_ || sourceIndex() < 4) return;
    if (sampleRatePending()) {
        if (previouslyReady) emit sourceChanged();
        return;
    }
    bool changed = false;
    if (lastStats_.sourceReady && lastStats_.source.centerFrequency > 0.0
        && lastStats_.source.centerFrequency != centerFrequency()) {
        config_.source.center_frequency = lastStats_.source.centerFrequency;
        if (spectrumItem_) spectrumItem_->clearHistory();
        changed = true;
    }
    const double rate = lastStats_.source.sampleRate;
    if (rate != previousRate || (config_.source.streamDeterminesRate() && !previouslyReady)) {
        fitTuningToRate(rate);
        applyDisplaySettings();
        changed = true;
    }
    if (changed) {
        applyDemodParams();
        emit sourceChanged();
        emit tuningChanged();
        emit demodChanged();
        emit displayChanged();
    }
}

} // namespace sdrx
