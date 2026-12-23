#include "app/AppController.h"
#include <QJsonArray>
#include <QDateTime>
#include <QTimeZone>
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
    if (s.frontend.referenceChannel>=0)
        key.append(QJsonArray{QStringLiteral("coherent_reference"),s.frontend.referenceChannel});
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
    const auto now=QDateTime::currentSecsSinceEpoch();
    const auto offset = table.offset(profile,gain,qRound64(activeFrequency()),now);
    const auto stale=running_ && (!receiveReady() || lastStats_.calibrationHold || !lastStats_.channels[activeVfo()].receiving);
    const bool expired=!offset && table.offset(profile,gain,qRound64(activeFrequency())).has_value();
    const auto sample=powerMeasurement_ && engine_ ? engine_->powerSample(powerMeasurement_->vfo) : PowerSample{};
    const auto& points = table.references();
    const int count = static_cast<int>(std::count_if(points.begin(),points.end(),[&](const auto& p){return p.profile == profile;}));
    return {{"available", !profile.empty()}, {"matched", offset.has_value() && !stale}, {"offset",stale ? 0 : offset.value_or(0)},
            {"expired",expired},{"hold",stale},{"overloaded",lastStats_.adcOverload},{"samples",qulonglong(sample.samples)},
            {"target",qulonglong(sample.target)},{"variance",sample.variance},{"referenceChannel",config_.source.frontend.referenceChannel}, {"points",count},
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
        rows.append(QVariantMap{{"hz",p->frequencyHz},{"gain",p->gainCentiDb/100.0},{"offset",p->offsetDb},
            {"source",QString::fromStdString(p->referenceSource)},{"environment",QString::fromStdString(p->environment)},
            {"measured",p->measuredUtc ? QDateTime::fromSecsSinceEpoch(p->measuredUtc,QTimeZone::UTC).toString(Qt::ISODate) : QString{}},
            {"expires",p->expiresUtc ? QDateTime::fromSecsSinceEpoch(p->expiresUtc,QTimeZone::UTC).toString(Qt::ISODate) : QString{}},
            {"expired",!p->validAt(QDateTime::currentSecsSinceEpoch())},{"referenceChannel",p->referenceChannel},
            {"loss",p->lossDb},{"uncertainty",p->uncertaintyDb},{"samples",p->samples},
            {"mean",p->meanPower},{"variance",p->variance},{"rate",p->sampleRate}});
    return rows;
}
bool AppController::measurePowerReference(double referenceDbm) {
    return measurePowerReferenceWithDetails(referenceDbm,{});
}
bool AppController::measurePowerReferenceWithDetails(double referenceDbm,const QVariantMap& details) {
    const auto profile=calibrationProfile();
    if (!std::isfinite(referenceDbm) || referenceDbm < -160 || referenceDbm > 20 || profile.first.empty() ||
        powerMeasurement_ || !receiveReady() || !lastStats_.channels[activeVfo()].receiving || !config_.writable) return false;
    PowerReference point{profile.first,profile.second,qRound64(activeFrequency()),0.};
    point.referenceChannel=config_.source.frontend.referenceChannel;
    point.environment=details.value("environment").toString().trimmed().toStdString();
    point.referenceSource=details.value("source").toString().trimmed().toStdString();
    bool validLoss=false,validUncertainty=false,validDays=false;
    point.lossDb=details.value("loss",0.).toDouble(&validLoss);
    point.uncertaintyDb=details.value("uncertainty",-1.).toDouble(&validUncertainty);
    const int days=details.value("days",365).toInt(&validDays);
    if (!validLoss || !validUncertainty || !validDays || days<1 || days>3650 || !PowerCalibration{}.record(point)
        || !engine_ || !engine_->beginPowerWindow(activeVfo())) return false;
    auto& m=powerMeasurement_.emplace();
    m.point=std::move(point);m.validDays=days;m.revision=engine_->rfRevision();
    m.profile=profile; m.hz=qRound64(activeFrequency()); m.vfo=activeVfo(); m.mode=activeMode(); m.bandwidth=activeBandwidth();
    m.center=centerFrequency(); m.ppm=devicePpm();
    m.referenceDbm=referenceDbm; m.gaps=lastStats_.iqGapCount;m.drops=lastStats_.samplesDropped;
    m.overflows=lastStats_.sourceOverflows;
    m.generation=engineGeneration_; m.clock.start();
    emit settingsChanged(); return true;
}
bool AppController::powerConditionsMatch() const {
    const auto& m = *powerMeasurement_;
    return m.profile == calibrationProfile() && m.generation == engineGeneration_ && receiveReady() &&
        lastStats_.channels[activeVfo()].receiving && m.drops == lastStats_.samplesDropped &&
        m.overflows == lastStats_.sourceOverflows && m.gaps==lastStats_.iqGapCount && engine_ &&
        engine_->rfRevision()==m.revision && !lastStats_.adcOverload &&
        m.hz == qRound64(activeFrequency()) && m.center == centerFrequency() && m.ppm == devicePpm() &&
        m.vfo == activeVfo() && m.mode == activeMode() && m.bandwidth == activeBandwidth();
}
void AppController::cancelPowerMeasurement() {
    if (engine_ && powerMeasurement_) engine_->cancelPowerWindow(powerMeasurement_->vfo);
    powerMeasurement_.reset();
    emit settingsChanged();
    emit errorOccurred(uiText("校准中断：接收条件改变或有效样本不足"));
}
void AppController::updatePowerMeasurement() {
    auto& m = *powerMeasurement_;
    if (!powerConditionsMatch() || m.clock.elapsed()>6500) {cancelPowerMeasurement();return;}
    const auto sample=engine_->powerSample(m.vfo);
    if (sample.interrupted || sample.overloaded || (sample.complete && !(sample.mean>1.e-18))) {
        cancelPowerMeasurement();return;
    }
    if (!sample.complete) {emit powerCalibrationChanged();return;}
    auto& point=m.point;
    point.offsetDb=m.referenceDbm-point.lossDb-10.*std::log10(sample.mean);
    point.samples=sample.samples;point.meanPower=sample.mean;point.variance=sample.variance;
    point.sampleRate=sample.rate;
    point.measuredUtc=QDateTime::currentSecsSinceEpoch();
    point.expiresUtc=point.measuredUtc+qint64(m.validDays)*86400;
    const bool saved=config_.display.calibration.record(point);
    powerMeasurement_.reset();
    if (saved) scheduleSave(); else emit errorOccurred(uiText("校准点超出范围或参考表已满"));
    emit settingsChanged();
}
void AppController::clearPowerReferences() {
    const auto profile=calibrationProfile().first;
    if (profile.empty() || !config_.writable) return;
    if (engine_ && powerMeasurement_) engine_->cancelPowerWindow(powerMeasurement_->vfo);
    powerMeasurement_.reset(); config_.display.calibration.forget(profile);
    scheduleSave(); emit settingsChanged();
}
} // namespace sdrx
