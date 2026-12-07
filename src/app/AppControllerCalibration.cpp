#include "app/AppController.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <tuple>

namespace sdrx {
std::pair<std::string,int> AppController::calibrationProfile() const {
    if (sourceIndex() != 2 || !engine_ || !deviceCapabilities_.known || hardwareAgc() || config_.source.rtl_agc || deviceCapabilities_.calibrationId.empty()) return {};
    const auto& s = config_.source;
    QJsonArray key{QString::fromStdString(deviceCapabilities_.driverKey), QString::fromStdString(deviceCapabilities_.calibrationId), QString::fromStdString(deviceCapabilities_.hardwareKey), sampleRate(), int(s.decimation),
        QString::fromStdString(deviceFrontend_.antenna), deviceFrontend_.bandwidthHz, s.direct_sampling, s.offset_tuning,
        s.frequency_shift_enabled ? s.frequency_shift_hz : 0.0, s.airspy.spyVerter, s.bias_tee, s.bitpack};
    if (deviceFrontend_.channel || !deviceFrontend_.clockSource.empty() || !deviceFrontend_.timeSource.empty() || deviceFrontend_.trackingFilter || deviceFrontend_.hdr)
        key.append(QJsonArray{QStringLiteral("frontend"), int(deviceFrontend_.channel),QString::fromStdString(deviceFrontend_.clockSource),QString::fromStdString(deviceFrontend_.timeSource),deviceFrontend_.trackingFilter,deviceFrontend_.hdr});
    // Use one physical stage as the gain axis. Retain the other stages and
    // the difference between total and axis readback as part of the profile.
    double axis = deviceGain();
    bool first = true;
    for (const auto& [name, gain] : deviceFrontend_.gainStages) {
        key.append(QString::fromStdString(name));
        if (first) { axis=gain; first=false; key.append(qRound((deviceGain()-axis)*100)); }
        else key.append(qRound(gain*100));
    }
    const auto iq = inputProcessing();
    if (iq.correction || iq.invertSpectrum || iq.removeDc)
        key.append(QJsonArray{QStringLiteral("input"), iq.correction, iq.invertSpectrum, iq.removeDc});
    return {QJsonDocument(key).toJson(QJsonDocument::Compact).toStdString(),qRound(axis*100)};
}
QVariantMap AppController::powerCalibration() const {
    const auto [profile,gain] = calibrationProfile();
    const auto& table = config_.display.calibration;
    const auto offset = table.offset(profile,gain,qRound64(activeFrequency()));
    const auto& points = table.references();
    const int count = static_cast<int>(std::count_if(points.begin(),points.end(),[&](const auto& p){return p.profile == profile;}));
    return {{"available", !profile.empty()}, {"matched", offset.has_value()}, {"offset",offset.value_or(0)}, {"points",count},
            {"gain", gain / 100.0}, {"gainAxis", deviceFrontend_.gainStages.empty() ? uiText("总增益") : QString::fromStdString(deviceFrontend_.gainStages.begin()->first)},
            {"measuring",powerMeasurement_.has_value()}};
}
QVariantList AppController::powerReferencePoints() const {
    const auto profile = calibrationProfile().first;
    std::vector<const PowerReference*> points;
    for (const auto& p : config_.display.calibration.references())
        if (p.profile == profile) points.push_back(&p);
    std::sort(points.begin(), points.end(), [](const auto* a, const auto* b) {
        return std::tie(a->gainCentiDb, a->frequencyHz) < std::tie(b->gainCentiDb, b->frequencyHz);
    });
    QVariantList rows;
    for (const auto* p : points)
        rows.append(QVariantMap{{"hz", p->frequencyHz}, {"gain", p->gainCentiDb / 100.0}, {"offset", p->offsetDb}});
    return rows;
}
bool AppController::measurePowerReference(double referenceDbm) {
    const auto profile=calibrationProfile();
    if (!std::isfinite(referenceDbm) || referenceDbm < -160 || referenceDbm > 20 || profile.first.empty() ||
        powerMeasurement_ || !receiveReady() || !lastStats_.channels[activeVfo()].receiving || !config_.writable) return false;
    auto& m=powerMeasurement_.emplace();
    m.profile=profile; m.hz=qRound64(activeFrequency()); m.vfo=activeVfo(); m.mode=activeMode(); m.bandwidth=activeBandwidth();
    m.center=centerFrequency(); m.ppm=devicePpm();
    m.referenceDbm=referenceDbm; m.samples=lastStats_.samplesRead; m.drops=lastStats_.samplesDropped;
    m.generation=engineGeneration_; m.clock.start();
    emit settingsChanged(); return true;
}
bool AppController::powerConditionsMatch() const {
    const auto& m = *powerMeasurement_;
    return m.profile == calibrationProfile() && m.generation == engineGeneration_ && receiveReady() &&
        lastStats_.channels[activeVfo()].receiving && m.drops == lastStats_.samplesDropped &&
        m.hz == qRound64(activeFrequency()) && m.center == centerFrequency() && m.ppm == devicePpm() &&
        m.vfo == activeVfo() && m.mode == activeMode() && m.bandwidth == activeBandwidth();
}
void AppController::cancelPowerMeasurement() {
    powerMeasurement_.reset();
    emit settingsChanged();
    emit errorOccurred(uiText("校准中断：接收条件改变或有效样本不足"));
}
void AppController::updatePowerMeasurement() {
    auto& m = *powerMeasurement_;
    const auto& meter = lastStats_.channels[activeVfo()];
    const auto elapsed = m.clock.elapsed();
    if (!powerConditionsMatch() || elapsed > 6500) {
        cancelPowerMeasurement();
        return;
    }
    if (elapsed < 500 || lastStats_.samplesRead == m.samples || !std::isfinite(meter.referenceDb) || meter.referenceDb <= -180) return;
    m.samples=lastStats_.samplesRead; m.sum+=std::pow(10.0, meter.referenceDb/10.0); ++m.readings;
    if (elapsed < 2500 || m.readings < 5) return;
    const double offset=m.referenceDbm-10.0*std::log10(m.sum/m.readings);
    const bool saved=config_.display.calibration.record({m.profile.first,m.profile.second,m.hz,offset});
    powerMeasurement_.reset();
    if (saved) scheduleSave(); else emit errorOccurred(uiText("校准点超出范围或参考表已满"));
    emit settingsChanged();
}
void AppController::clearPowerReferences() {
    const auto profile=calibrationProfile().first;
    if (profile.empty() || !config_.writable) return;
    powerMeasurement_.reset(); config_.display.calibration.forget(profile);
    scheduleSave(); emit settingsChanged();
}
} // namespace sdrx
