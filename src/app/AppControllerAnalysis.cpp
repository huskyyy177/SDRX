#include "app/UiText.h"
#include "app/AppController.h"
#include <QBuffer>
#include "dsp/ModulationTiming.h"
#include "dsp/ProtocolSlice.h"
#include "dsp/DspUtil.h"
#include <QDateTime>
#include <QDir>
#include <algorithm>
#include <cmath>

namespace sdrx {
QString AppController::notchEditToken() const {
    const auto id = activeVfo();
    const auto& bank = config_.ifSettings[id];
    // An absolute notch's editable offset also changes when its VFO moves.
    return QString::number(id) + "/" + QString::number(notchRevision_) + "/"
         + (bank.track ? QString{} : QString::number(activeFrequency(), 'g', 17));
}
QVariantMap AppController::ifOptions() const {
    const auto& s = config_.ifSettings[activeVfo()];
    QVariantMap options;
    for (const auto f : ifFlags) options.insert(f.key, s.*f.member);
    for (const auto f : ifNumbers) options.insert(f.key, s.*f.member);
    QVariantList rows;
    for (std::size_t i = 0; i < s.notchCount; ++i) {
        const auto& n = s.notches[i];
        rows.append(QVariantMap{{"offset", n.frequencyHz - (s.track ? 0.0 : activeFrequency())},
                                {"width", n.widthHz}, {"depth", n.depthDb}});
    }
    options.insert("notches", rows);
    options.insert("editToken", notchEditToken());
    QVariantList markers = rows;
    if (!s.asymmetric) {
        for (const auto& row : rows) {
            auto mirror = row.toMap();
            const double offset = mirror.value("offset").toDouble();
            if (offset == 0.0) continue;
            mirror.insert("offset", -offset);
            markers.append(mirror);
        }
    }
    options.insert("markers", markers);
    return options;
}
void AppController::finishIfEdit() {
    applyDemodParams();
    resetProbe();
    emit settingsChanged();
    scheduleSave();
}
bool AppController::setIfOption(const QString& key, const QVariant& value) {
    auto& s = config_.ifSettings[activeVfo()];
    for (auto field : ifFlags) {
        if (key != field.key) continue;
        if (value.metaType().id() != QMetaType::Bool) return false;
        const bool enabled = value.toBool();
        if (s.*field.member == enabled) return true;
        if (field.member == &IfSettings::track) {
            const double delta = enabled ? -activeFrequency() : activeFrequency();
            for (std::size_t i = 0; i < s.notchCount; ++i) {
                const double target = s.notches[i].frequencyHz + delta;
                if (enabled ? std::abs(target) > 50e6 : !validReceiveFrequency(target)) {
                    emit errorOccurred(uiText("陷波频率超出范围，请先编辑或移除该项")); return false;
                }
            }
            for (std::size_t i = 0; i < s.notchCount; ++i) s.notches[i].frequencyHz += delta;
            ++notchRevision_;
        }
        s.*field.member = enabled;
        finishIfEdit();
        return true;
    }
    bool ok = false;
    const double n = value.toDouble(&ok);
    for (auto field : ifNumbers) {
        if (key != field.key) continue;
        if (!ok || !std::isfinite(n) || n < field.low || n > field.high) return false;
        if ((field.member == &IfSettings::lowHz && n >= s.highHz) || (field.member == &IfSettings::highHz && n <= s.lowHz)) {
            emit errorOccurred(uiText("中频通带下限必须低于上限")); return false;
        }
        if (s.*field.member != n) { s.*field.member = n; finishIfEdit(); }
        return true;
    }
    return false;
}
bool AppController::editIfNotch(int index, double offset, double width, double depth, const QString& token) {
    if (!token.isEmpty() && token != notchEditToken()) return false;
    auto& s = config_.ifSettings[activeVfo()];
    if (index < -1 || index >= static_cast<int>(s.notchCount) || !std::isfinite(offset) || std::abs(offset) > 50e6
        || !std::isfinite(width) || width < 1 || width > 2e6 || !std::isfinite(depth) || depth < 0 || depth > 160) return false;
    if (index == -1 && s.notchCount == s.maxNotches) { emit errorOccurred(uiText("每个 VFO 最多可添加 8 个陷波")); return false; }
    const double frequency = offset + (s.track ? 0.0 : activeFrequency());
    if (!s.track && !validReceiveFrequency(frequency)) return false;
    if (index == -1) index = static_cast<int>(s.notchCount++);
    s.notches[index] = {frequency, width, depth};
    ++notchRevision_;
    finishIfEdit();
    return true;
}
bool AppController::removeIfNotch(int index, const QString& token) {
    if (!token.isEmpty() && token != notchEditToken()) return false;
    auto& s = config_.ifSettings[activeVfo()];
    if (index < 0 || index >= static_cast<int>(s.notchCount)) return false;
    std::move(s.notches.begin() + index + 1, s.notches.begin() + s.notchCount, s.notches.begin() + index);
    s.notches[--s.notchCount] = {};
    ++notchRevision_;
    finishIfEdit();
    return true;
}
void AppController::clearIfNotches() {
    auto& s = config_.ifSettings[activeVfo()];
    s.notches = {}; s.notchCount = 0;
    ++notchRevision_;
    finishIfEdit();
}

void AppController::clearProbeReading() {
    ++instrumentRevision_;
    instrumentHold_=false;
    instrumentPending_=false;
    instrumentReading_.reset();
    vectorResult_={};
    ofdmResult_={};
    zoomSpectrum_.reset();
    zoomTrace_={};
    zoomReading_={};
    sliceLatest_={}; sliceFrozen_={};
    integration_.clear();
    integratedEnergy_ = integratedCount_ = 0;
    referenceDb_.reset();
    probeGeneration_ = 0;
    probeFrame_.clear();
    emit probeChanged();
}
int AppController::analysisInput() const {
    const auto route = config_.analysisInputs.find(activeVfo());
    return route != config_.analysisInputs.end() && config_.hasVfo(route->second) ? route->second : activeVfo();
}
void AppController::setAnalysisInput(int id) {
    if (!config_.hasVfo(id) || id == analysisInput()) return;
    if (id == activeVfo()) config_.analysisInputs.erase(activeVfo());
    else config_.analysisInputs[activeVfo()] = id;
    resetProbe(); emit settingsChanged(); scheduleSave();
}
void AppController::resetProbe() {
    clearProbeReading();
    if (engine_ && displayTap_ != ProbeTap::Off) engine_->requestProbe(analysisInput(), 0);
    updateProbeRouting();
}
void AppController::selectProbe(int tap, bool integrate) {
    if (tap < 0 || tap >= static_cast<int>(ProbeTap::Count)) return;
    if (displayTap_ == static_cast<ProbeTap>(tap) && integrate_ == integrate) return;
    const auto vectorOrOfdm=[](ProbeTap t){return t==ProbeTap::Vector || t==ProbeTap::Ofdm;};
    const bool share=instrumentHold_ && instrumentReading_ && vectorOrOfdm(displayTap_)
        && vectorOrOfdm(static_cast<ProbeTap>(tap)) && !integrate;
    displayTap_ = static_cast<ProbeTap>(tap);
    integrate_ = integrate;
    if (share) {
        // Both instruments observe the same filtered IF. VFO/tuning changes
        // still invalidate it in updateProbeRouting, including while held.
        updateProbeRouting();
        if (instrumentHold_ && instrumentReading_) return refreshInstrument();
    }
    resetProbe();
}
void AppController::updateProbeRouting() {
    if (snrFile_.isOpen() && (!running_ || !config_.hasVfo(loggerVfo_))) stopSnrLog();
    const int source = analysisInput();
    const double hz = source ? config_.auxiliary(source).frequency : tunedFrequency();
    const double width = source ? config_.auxiliary(source).bandwidth_hz : bandwidthHz();
    const auto& mode = source ? config_.auxiliary(source).mode : config_.demod.mode;
    if (displayTap_ != ProbeTap::Off && (probeVfo_ != source || probeMode_ != mode ||
            probeFrequency_ != hz || probeBandwidth_ != width || !running_)) {
        if (engine_) engine_->requestProbe(source, 0);
        clearProbeReading();
    }
    probeVfo_ = source; probeMode_ = mode;
    probeFrequency_ = hz; probeBandwidth_ = width;
    for (int i = 0; engine_ && i < kMaxVfos; ++i) {
        const auto display = i == source && running_ ? displayTap_ : ProbeTap::Off;
        unsigned mask = tapBit(display);
        if (display==ProbeTap::Zoom) mask|=tapBit(ProbeTap::InputIf);
        if (instrumentHold_) mask=0;
        if (snrFile_.isOpen() && i == loggerVfo_) mask |= tapBit(ProbeTap::InputIf);
        engine_->requestProbe(i, mask, integrate_ ? display : ProbeTap::Off, zoomSettings_);
    }
    if (running_ && engine_ && (displayTap_ != ProbeTap::Off || snrFile_.isOpen())) {
        if (!probeTimer_.isActive()) probeTimer_.start();
    } else probeTimer_.stop();
}
void AppController::setIntegrationSeconds(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.1 || seconds > 120 || config_.integrationSeconds == seconds) return;
    config_.integrationSeconds = seconds;
    resetProbe(); scheduleSave();
}
void AppController::captureReference() {
    if (integrate_ && probeFrame_.contains("powerDb")) {
        referenceDb_ = probeFrame_.value("powerDb").toDouble();
        probeFrame_.insert("referenceDb", *referenceDb_);
        emit probeChanged();
    }
}
bool AppController::tuneToProbePeak() {
    if (!running_ || displayTap_ != ProbeTap::Fine || !probeFrame_.contains("peakHz") || probeFrame_.value("peakDb").toDouble() < -150) return false;
    if (analysisInput() != probeVfo_ || probeFrame_.value("vfo", -1).toInt() != probeVfo_
        || std::abs(probeFrame_.value("frequency").toDouble() - probeFrequency_) > .5) return false;
    return tuneActive(probeFrequency_ + probeFrame_.value("peakHz").toDouble());
}
void AppController::updateProbeDisplay(const ProbeReading& reading, const ProbeSpectrum& spectrum) {
    if (probeGeneration_ != reading.generation) { clearProbeReading(); probeGeneration_ = reading.generation; }
    if (!spectrum.db.empty()) {
        QVariantList trace;
        const auto groups = std::min<std::size_t>(640, spectrum.db.size());
        trace.reserve(groups);
        for (std::size_t i = 0; i < groups; ++i) {
            const auto begin = spectrum.db.begin() + i * spectrum.db.size() / groups;
            const auto end = spectrum.db.begin() + (i + 1) * spectrum.db.size() / groups;
            trace.append(*std::max_element(begin, end));
        }
        if (displayTap_ == ProbeTap::ProcessedIf && !reading.samples.empty()) {
            sliceLatest_=reading;
            // Adjacent samples preserve time and phase. Only copy a visible sweep.
            QVariantList inPhase, quadrature;
            const auto length = std::min<std::size_t>(256, reading.samples.size());
            inPhase.reserve(length); quadrature.reserve(length);
            for (std::size_t i = 0; i < length; ++i) {
                inPhase.append(reading.samples[i].real());
                quadrature.append(reading.samples[i].imag());
            }
            probeFrame_.insert("scopeI", inPhase); probeFrame_.insert("scopeQ", quadrature);
        }
        QVariantMap metrics;
        if (spectrum.snrValid) metrics.insert("snr",spectrum.snrDb);
        if (spectrum.channelDb) metrics.insert("channel",*spectrum.channelDb);
        if (spectrum.occupiedHz) metrics.insert("occupied",*spectrum.occupiedHz);
        if (spectrum.tone) {
            const auto& tone=*spectrum.tone;
            metrics.insert("thd",tone.thd); metrics.insert("thdn",tone.thdn);
            metrics.insert("sinad",tone.sinad); metrics.insert("sfdr",tone.sfdr);
        }
        probeFrame_.insert("metrics",metrics);
        probeFrame_.insert("trace", trace);
        probeFrame_.insert("firstHz", spectrum.firstHz);
        probeFrame_.insert("lastHz", spectrum.firstHz + (spectrum.db.size()-1) * spectrum.binHz);
        probeFrame_.insert("binHz", spectrum.binHz);
        probeFrame_.insert("peakHz", spectrum.peakHz);
        probeFrame_.insert("peakDb", spectrum.peakDb);
        probeFrame_.insert("rate", reading.rate);
        probeFrame_.insert("vfo", probeVfo_);
        probeFrame_.insert("frequency", reading.format.tunedHz);
        probeFrame_.insert("generation", static_cast<double>(reading.generation));
        if (displayTap_==ProbeTap::Zoom) {
            const auto plan=ZoomDdc::plan(reading.rate,reading.format.shift,zoomSettings_);
            probeFrame_["rbw"]=plan.rbwHz();
            probeFrame_["zoomSize"]=int(plan.size);
            probeFrame_["zoomFactor"]=int(plan.factor);
            probeFrame_["duration"]=plan.size ? plan.size/plan.rate : 0.;
        }
    }
    if (integrate_ && reading.count) {
        integration_.push_back({reading.energy, static_cast<double>(reading.count)});
        integratedCount_ += reading.count;
        integratedEnergy_ += reading.energy;
        const double window = config_.integrationSeconds * reading.rate;
        while (integratedCount_ > window && !integration_.empty()) {
            auto& front = integration_.front();
            const double remove = std::min(front.count, integratedCount_ - window);
            const double energy = front.energy * (remove / front.count);
            integratedEnergy_ -= energy; integratedCount_ -= remove;
            front.count -= remove; front.energy -= energy;
            if (front.count <= 0.0) integration_.pop_front();
        }
        probeFrame_.insert("powerDb", powerToDb(integratedEnergy_ / std::max(1.0, integratedCount_)));
        probeFrame_.insert("seconds", integratedCount_ / reading.rate);
        if (referenceDb_) probeFrame_.insert("referenceDb", *referenceDb_);
    }
    emit probeChanged();
}
void AppController::pollProbes() {
    if (!engine_ || !running_) return;
    const bool due = snrFile_.isOpen() && snrClock_.elapsed() >= nextSnrMs_;
    auto read = [&](int vfo, ProbeTap tap, bool display, bool record) {
        auto reading = engine_->takeProbe(vfo, tap);
        const double frequency = vfo ? config_.auxiliary(vfo).frequency : tunedFrequency();
        const double width = vfo ? config_.auxiliary(vfo).bandwidth_hz : bandwidthHz();
        const auto mode = demodModeFromString(vfo ? config_.auxiliary(vfo).mode : config_.demod.mode);
        if (!reading.generation || std::abs(reading.format.tunedHz - frequency) > 0.5
            || std::abs(reading.format.bandwidth - width) > 0.5 || reading.format.mode != static_cast<int>(mode)) return;
        if (tap==ProbeTap::Vector) return updateVector(std::move(reading));
        if (tap==ProbeTap::Ofdm) return updateOfdm(std::move(reading));
        if (tap==ProbeTap::Zoom) {
            if (reading.generation==probeGeneration_ && !reading.samples.empty()) {
                zoomReading_=std::move(reading);
                renderZoom();
            }
            return;
        }
        auto& transform = tap == ProbeTap::Fine ? fineFft_ : probeFft_;
        const auto spectrum = transform.measure(reading, tap);
        if (display) updateProbeDisplay(reading, spectrum);
        if (record && !spectrum.db.empty()) recordSnr(reading, spectrum);
    };
    const bool overview=displayTap_==ProbeTap::Zoom && !instrumentHold_;
    const bool share = (displayTap_ == ProbeTap::InputIf || overview) && analysisInput() == loggerVfo_;
    if (overview) read(analysisInput(),ProbeTap::InputIf,true,due && share);
    if (displayTap_ != ProbeTap::Off && !instrumentHold_) read(analysisInput(), displayTap_, true, due && share);
    if (due && !share) read(loggerVfo_, ProbeTap::InputIf, false, true);
}
QVariantMap AppController::snrLog() const {
    return {{"enabled", snrFile_.isOpen()}, {"path", snrFile_.fileName()}, {"count", snrRows_},
            {"interval", config_.snrIntervalSeconds}, {"history", snrHistory_}, {"vfo", QString::fromStdString(vfoName(loggerVfo_))}};
}
void AppController::setSnrInterval(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.1 || seconds > 60) return;
    config_.snrIntervalSeconds = seconds;
    if (snrFile_.isOpen()) nextSnrMs_ = snrClock_.elapsed() + qRound64(seconds * 1000);
    emit snrChanged(); scheduleSave();
}
void AppController::stopSnrLog() {
    if (snrFile_.isOpen()) { snrFile_.close(); emit snrChanged(); }
}
QVariantMap AppController::frozenTiming() const {
    QVariantMap result;
    if (auto prefix=measureCyclicPrefix(sliceFrozen_.samples)) {
        result.insert("spacingHz",sliceFrozen_.rate/prefix->useful);
        result.insert("prefix",prefix->prefix); result.insert("correlation",prefix->correlation);
    }
    if (auto clock=measurePhaseClock(sliceFrozen_.samples,sliceFrozen_.rate)) result.insert("phaseClockHz",*clock);
    if (auto burst=measureBurstPeriod(sliceFrozen_.samples,sliceFrozen_.rate)) result.insert("periodMs",1000 * *burst);
    return result;
}
QVariantMap AppController::sliceProbe(bool freeze,bool fsk,double level,double baud) {
    if (freeze) sliceFrozen_=sliceLatest_;
    auto result=sliceProtocol(sliceFrozen_.samples,sliceFrozen_.rate,fsk,level,baud);
    QVariantList wave; for(float v:result.wave) wave.append(v);
    QVariantList eye; eye.reserve(qsizetype(result.eye.size()));
    for (float point : result.eye) eye.append(point);
    return {{"eye",eye},{"bits",QString::fromStdString(result.bits)},{"wave",wave},{"baud",result.baud},{"preamble",result.preamble}};
}
bool AppController::toggleSnrLog() {
    if (snrFile_.isOpen()) { stopSnrLog(); updateProbeRouting(); return true; }
    if (!receiveReady()) { emit errorOccurred(uiText("请先开始接收并等待采样")); return false; }
    if (!QDir().mkpath(recordingDirectory())) { emit errorOccurred(uiText("无法创建 SNR 录制目录")); return false; }
    const auto stamp = QDateTime::currentDateTimeUtc().toString("yyyyMMdd_HHmmss_zzz");
    snrFile_.setFileName(QDir(recordingDirectory()).filePath("snr_" + stamp + ".csv"));
    const QByteArray header = "utc,elapsed_s,vfo,frequency_hz,bandwidth_hz,snr_db,valid\n";
    if (!snrFile_.open(QIODevice::WriteOnly | QIODevice::NewOnly) || snrFile_.write(header) != header.size() || !snrFile_.flush()) {
        emit errorOccurred(uiText("无法写入 SNR 日志：") + snrFile_.errorString()); stopSnrLog(); return false;
    }
    loggerVfo_ = activeVfo(); snrRows_ = 0; snrHistory_.clear();
    snrClock_.start(); nextSnrMs_ = 0;
    updateProbeRouting(); emit snrChanged(); return true;
}
void AppController::recordSnr(const ProbeReading& reading, const ProbeSpectrum& spectrum) {
    const auto now = snrClock_.elapsed();
    const auto interval = qRound64(config_.snrIntervalSeconds * 1000);
    nextSnrMs_ += (1 + (now - nextSnrMs_) / interval) * interval;
    const QString value = spectrum.snrValid ? QString::number(spectrum.snrDb, 'f', 2) : QString{};
    const QByteArray row = QStringLiteral("%1,%2,%3,%4,%5,%6,%7\n")
        .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), QString::number(now / 1000.0, 'f', 3),
             QString::fromStdString(vfoName(loggerVfo_)), QString::number(reading.format.tunedHz, 'f', 2),
             QString::number(reading.format.bandwidth, 'f', 2), value, spectrum.snrValid ? "1" : "0").toUtf8();
    if (snrFile_.write(row) != row.size() || !snrFile_.flush()) {
        emit errorOccurred(uiText("SNR 日志写入失败：") + snrFile_.errorString()); stopSnrLog(); updateProbeRouting(); return;
    }
    ++snrRows_;
    snrHistory_.append(QVariantMap{{"time", now / 1000.0}, {"valid", spectrum.snrValid}, {"db", spectrum.snrDb}});
    if (snrHistory_.size() > 300) snrHistory_.removeFirst();
    emit snrChanged();
}
} // namespace sdrx

QVariantMap sdrx::AppController::densityMeasurement(bool enabled,double threshold,double mask,double seconds,bool reset,
                                                    double spacing,double adjacentWidth) {
    const auto mode=demodModes().value(activeMode());
    const auto mid=activeFrequency()+ifCenterShift(mode.toStdString(),activeBandwidth());
    if (!enabled || !engine_ || !running_ || !(seconds>=1 && seconds<=120 && threshold>=-180 &&
        threshold<=20 && mask>=-180 && mask<=20 && activeBandwidth()>=sampleRate()/config_.display.fft_size)) {
        density_.store({});
        return {};
    }
    const DensitySettings options{mid,activeBandwidth(),threshold,mask,seconds,spacing,adjacentWidth};
    auto measurement=density_.load();
    if (reset || !measurement || measurement->settings!=options) {
        density_.store(std::make_shared<SpectrumDensity>(options));
        return {};
    }
    const auto s=measurement->snapshot();
    if (!s.observed || s.rate!=sampleRate() || s.center!=centerFrequency()) return {};
    QImage heat(s.columns,s.rows,QImage::Format_RGB32);
    const double maxValue=std::max(1e-9,double(*std::max_element(s.density.begin(),s.density.end())));
    for (int y=0;y<s.rows;++y) {
        auto* pixels=reinterpret_cast<QRgb*>(heat.scanLine(y));
        for (int x=0;x<s.columns;++x) {
            const double v=std::sqrt(s.density[y*s.columns+x]/maxValue);
            const auto scale=[](double n){return std::clamp(int(n),0,255);};
            pixels[x]=qRgb(scale(10+410*std::max(0.,v-.4)),scale(20+280*v),scale(33+350*v-290*v*v));
        }
    }
    QByteArray bytes;
    QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly);
    heat.save(&buffer,"PNG");
    QVariantMap result{{"image","data:image/png;base64,"+QString::fromLatin1(bytes.toBase64())},
        {"center",s.center},{"rate",s.rate},{"bandCenter",mid},{"width",activeBandwidth()},
        {"power",s.powerDb},{"peak",s.peakPsd},{"enbw",s.enbw},{"coverage",100*s.coverage()},
        {"occupancy",100.*s.busy/s.observed},{"exceeded",100.*s.aboveMask/s.observed},
        {"p50",s.quantile(.50)},{"p95",s.quantile(.95)},{"windows",qulonglong(s.windows)},
        {"time",s.observed/s.rate}};
    if (s.lowerValid) result["lower"]=s.lowerDb;
    if (s.upperValid) result["upper"]=s.upperDb;
    if (s.meanPower>1.e-19) {
        if (s.lowerValid && s.meanLower>1.e-19) result["lowerRatio"]=10*std::log10(s.meanLower/s.meanPower);
        if (s.upperValid && s.meanUpper>1.e-19) result["upperRatio"]=10*std::log10(s.meanUpper/s.meanPower);
    }
    return result;
}
