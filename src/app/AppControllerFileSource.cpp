#include "app/UiText.h"
#include "app/AppController.h"
#include "app/AppControllerUtils.h"
#include "app/SigMfImport.h"
#include "app/FileOverview.h"
#include <QtConcurrentRun>
#include "ui/SpectrumItem.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <cmath>
#include <stdexcept>

namespace sdrx {
using namespace controller_detail;

namespace {
bool isLegacyAudioRecording(const QString& path) {
    // Pre-type-marker SDRX recordings describe their media in this sidecar.
    // Untagged third-party IQ WAVs remain valid, including 48 kHz recordings.
    QFile sidecar(path + QStringLiteral(".json"));
    if (!sidecar.open(QIODevice::ReadOnly) || sidecar.size() > 1024 * 1024) return false;
    const auto metadata = QJsonDocument::fromJson(sidecar.readAll()).object();
    return metadata.value("sdrx_recording_version").toInt() >= 1
        && metadata.value("signal_type").toString() == QStringLiteral("audio");
}
} // namespace

std::unique_ptr<ISampleSource> AppController::createFileSource(bool paced, std::optional<double>* recordedCenter) const {
    if (config_.source.type == "raw" || config_.source.type == "sigmf" || config_.source.type == "sdriq") {
        RawIqSettings settings;
        settings.sampleRate = config_.source.raw_sample_rate;
        settings.centerFrequency = centerFrequency(); settings.format = config_.source.raw_format;
        auto path = fsPath(wavPath());
        if (config_.source.type == "sigmf") {
            SigMfMetadata metadata; QString error;
            if (!loadSigMfMetadata(wavPath(), metadata, &error)) throw std::runtime_error(error.toStdString());
            if (!metadata.select(config_.source.file_capture, config_.source.file_channel))
                throw std::runtime_error("Selected SigMF channel or capture is unavailable");
            if (recordedCenter && metadata.hasCenterFrequency) *recordedCenter = metadata.settings.centerFrequency;
            settings = metadata.settings; settings.centerFrequency = centerFrequency(); path = metadata.dataPath;
        }
        if (config_.source.type == "sdriq") {
            std::string error;
            if (!readSdrIqHeader(path, settings, error)) throw std::runtime_error(error);
            settings.centerFrequency = centerFrequency();
        }
        auto raw = std::make_unique<RawIqSource>(path, settings, paced && config_.source.file_loop, paced);
        if (!raw->isOpen()) throw std::runtime_error(raw->error());
        return raw;
    }
    if (isLegacyAudioRecording(wavPath())) throw std::runtime_error("SDRX audio recording cannot be opened as RF IQ");
    auto wav = std::make_unique<WavIqSource>(fsPath(wavPath()), paced && config_.source.file_loop, paced, config_.source.file_channel);
    if (!wav->isOpen()) throw std::runtime_error(wav->error());
    return wav;
}

QString AppController::sourceWarning() const {
    if (!engine_ || config_.source.type != "sigmf") return {};
    if (!sigmfRecordedCenter_)
        return uiText("SigMF 未提供中心频率，当前使用手动标定 %1。可在采样中心修改。").arg(formatFrequency(centerFrequency()));
    if (std::abs(*sigmfRecordedCenter_ - centerFrequency()) >= 0.5)
        return uiText("手动标定 %1，SigMF 记录的中心为 %2。")
            .arg(formatFrequency(centerFrequency()), formatFrequency(*sigmfRecordedCenter_));
    return {};
}

QString AppController::playbackIqStatus() const {
    if (sourceIndex() != 1 || !engine_) return {};
    const auto info = engine_->sourceInfo();
    const auto& recorded = info.recordedIqProcessing;
    if (!recorded) return uiText("录制时的 IQ 处理：未知");
    auto status = uiText("录制时：IQ 校正%1 · 频谱反转%2%3")
        .arg(recorded->correction ? uiText("开") : uiText("关"),
             recorded->invertSpectrum ? uiText("开") : uiText("关"),
             recorded->removeDc ? uiText(" · 独立去直流开") : QString{});
    if (const auto& rf = info.recordedRf) {
        status += uiText(" · 样本 %1 · %2 ppm").arg(rf->sampleStart).arg(rf->ppm);
        if (rf->deviceTimeNs) status += uiText(" · 设备块 %1 ns + %2 帧").arg(*rf->deviceTimeNs).arg(rf->blockOffset);
    }
    return status;
}

void AppController::launchOverview() {
    auto cancel=overviewCancel_=std::make_shared<std::atomic_bool>(false);
    auto watcher=new QFutureWatcher<QString>(this);
    connect(watcher,&QFutureWatcher<QString>::finished,this,[this,watcher,cancel]{
        if (!*cancel) { overview_=watcher->result(); emit overviewChanged(); }
        watcher->deleteLater();
    });
    auto source=createFileSource(false);
    watcher->setFuture(QtConcurrent::run([source=std::move(source),cancel]() mutable { return fileOverview(*source,*cancel); }));
}

IqProcessing AppController::inputProcessing() const {
    // Playback interprets the samples as stored, independently of live settings.
    return sourceIndex() == 1 ? playbackInputProcessing_
                              : IqProcessing{config_.source.iq_correction, config_.source.invert_spectrum, config_.source.remove_dc};
}

bool AppController::setInputProcessing(IqProcessing processing) {
    if (engine_ && !engine_->setInputCorrection(processing.correction, processing.invertSpectrum, processing.removeDc)) {
        lastReportedEngineError_ = uiText(engine_->lastError().c_str());
        emit errorOccurred(uiText("输入校正设置失败：%1").arg(lastReportedEngineError_));
        return false;
    }
    if (sourceIndex() == 1) {
        playbackInputProcessing_ = processing;
    } else {
        config_.source.remove_dc = processing.removeDc;
        config_.source.iq_correction = processing.correction;
        config_.source.invert_spectrum = processing.invertSpectrum;
        scheduleSave();
    }
    if (spectrumItem_) spectrumItem_->clearHistory();
    emit settingsChanged();
    return true;
}

QVariantMap AppController::inspectIqFile(const QUrl& url) const {
    QString path = url.toLocalFile();
    if (path.endsWith(".sigmf-data", Qt::CaseInsensitive)) { path.chop(11); path += ".sigmf-meta"; }
    if (path.endsWith(".sigmf-meta", Qt::CaseInsensitive)) {
        SigMfMetadata metadata;
        if (!loadSigMfMetadata(path, metadata)) return {};
        QStringList labels;
        for (const auto& part : metadata.captures)
            labels << QStringLiteral("%1   ·   %2   %3").arg(part.start).arg(part.frequency ? formatFrequency(*part.frequency) : QStringLiteral("—"), part.datetime);
        return {{"channels", metadata.settings.channels}, {"captures", labels}, {"continuous", metadata.continuous}};
    }
    if (isLegacyAudioRecording(path)) return {};
    WavIqSource source(fsPath(path), false, false);
    if (!source.isOpen()) return {};
    QFile sidecar(path + ".json");
    const bool sidecarIq = sidecar.size() <= 1024 * 1024 && sidecar.open(QIODevice::ReadOnly) && [&] {
        const auto meta = QJsonDocument::fromJson(sidecar.readAll()).object();
        return meta.value("sdrx_recording_version").toInt() >= 1 && meta.value("signal_type").toString() == "iq";
    }();
    const auto hint = sidecarIq ? WavMediaHint::TaggedIq : source.mediaHint();
    return {{"channels", source.channelPairs()}, {"hint", hint == WavMediaHint::LikelyAudio ? "audio" : hint == WavMediaHint::Uncertain ? "unknown" : "iq"}};
}

void AppController::loadWavFile(const QUrl& url, int channel, int capture) {
    if (!url.isLocalFile()) { emit errorOccurred(uiText("请选择本地 IQ WAV 文件")); return; }
    const QString suffix = QFileInfo(url.toLocalFile()).suffix().toLower();
    if (suffix == "sdriq") {
        RawIqSettings settings;
        std::string error;
        if (!readSdrIqHeader(fsPath(url.toLocalFile()), settings, error)) { emit errorOccurred(uiText(error.c_str())); return; }
        cancelDailyForSourceChange();
        config_.source.type = config_.source.file_type = "sdriq";
        config_.source.wav_path = url.toLocalFile().toStdString();
        config_.source.raw_center_frequency = config_.source.center_frequency = settings.centerFrequency;
        rebuildSource(); return;
    }
    if (suffix == "sigmf-meta" || suffix == "sigmf-data") { loadSigMfFile(url, channel, capture); return; }
    if (isLegacyAudioRecording(url.toLocalFile())) { emit errorOccurred(uiText("这是 SDRX 音频录音，不能作为射频 IQ 文件载入")); return; }
    WavIqSource candidate(fsPath(url.toLocalFile()), true, false, channel);
    if (!candidate.isOpen()) { emit errorOccurred(uiText("IQ 文件打开失败：%1").arg(uiText(candidate.error().c_str()))); return; }
    cancelDailyForSourceChange();
    config_.source.file_channel = channel; config_.source.file_capture = -1;
    config_.source.wav_path = url.toLocalFile().toStdString(); config_.source.type = "wav"; config_.source.file_type = "wav";
    config_.source.center_frequency = candidate.info().centerFrequency;
    config_.source.raw_center_frequency = centerFrequency(); rebuildSource();
}
bool AppController::loadRawFile(const QUrl& url, double rate, double centerHz, const QString& format) {
    if (!url.isLocalFile() || !std::isfinite(rate) || rate < 24000 || rate > kMaxSourceSampleRate
        || !std::isfinite(centerHz) || centerHz < 1 || centerHz >= 1e10
        || !iqFormat(format.toStdString())) {
        emit errorOccurred(uiText("RAW 参数无效，请选择本地文件并指定采样率、中心频率和 I/Q 数据格式")); return false;
    }
    RawIqSettings settings; settings.sampleRate=rate; settings.centerFrequency=centerHz; settings.format=format.toStdString();
    RawIqSource candidate(fsPath(url.toLocalFile()),settings,true,false);
    if (!candidate.isOpen()) { emit errorOccurred(uiText("RAW 打开失败：%1").arg(uiText(candidate.error().c_str()))); return false; }
    cancelDailyForSourceChange();
    config_.source.type="raw"; config_.source.file_type="raw"; config_.source.wav_path=url.toLocalFile().toStdString();
    config_.source.raw_sample_rate=rate; config_.source.raw_center_frequency=centerHz; config_.source.raw_format=format.toStdString();
    config_.source.center_frequency=centerHz; rebuildSource(); return engine_ != nullptr;
}
bool AppController::loadRawFileText(const QUrl& url, const QString& rateText, const QString& centerText, const QString& format) {
    static const QRegularExpression expression(QStringLiteral(R"(^\s*([+]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+))\s*(M|k)?(?:Sa/s|S/s|Hz)?\s*$)"), QRegularExpression::CaseInsensitiveOption);
    const auto match = expression.match(rateText); double center=0;
    if (!match.hasMatch() || !parseFrequency(centerText,&center)) { emit errorOccurred(uiText("RAW 参数格式无效，例如采样率 2.4M、中心频率 100 MHz")); return false; }
    double rate=match.captured(1).toDouble();
    if (match.captured(2).compare("m",Qt::CaseInsensitive)==0) rate*=1e6; else if (!match.captured(2).isEmpty()) rate*=1e3;
    return loadRawFile(url,rate,center,format);
}
bool AppController::loadSigMfFile(const QUrl& url, int channel, int capture) {
    if (!url.isLocalFile()) { emit errorOccurred(uiText("请选择本地 SigMF 元数据文件")); return false; }
    QString path=url.toLocalFile();
    if (path.endsWith(".sigmf-data",Qt::CaseInsensitive)) { path.chop(11); path += ".sigmf-meta"; }
    SigMfMetadata metadata; QString error;
    if (!loadSigMfMetadata(path,metadata,&error)) { emit errorOccurred(uiText("SigMF 导入失败：%1").arg(error)); return false; }
    if (!metadata.select(capture, channel)) {
        emit errorOccurred(uiText("无效的 SigMF 通道或采集段")); return false;
    }
    if (!metadata.hasCenterFrequency) metadata.settings.centerFrequency=config_.source.raw_center_frequency;
    if (metadata.settings.centerFrequency < 1.0 || metadata.settings.centerFrequency >= 1e10) {
        emit errorOccurred(uiText("SigMF 中心频率超出本应用支持范围（1 Hz 至 10 GHz），未更换当前信号源")); return false;
    }
    RawIqSource candidate(metadata.dataPath,metadata.settings,true,false);
    if (!candidate.isOpen()) { emit errorOccurred(uiText("SigMF 数据打开失败：%1").arg(uiText(candidate.error().c_str()))); return false; }
    cancelDailyForSourceChange();
    config_.source.file_channel = channel; config_.source.file_capture = capture;
    config_.source.type="sigmf"; config_.source.file_type="sigmf"; config_.source.wav_path=path.toStdString();
    config_.source.raw_sample_rate=metadata.settings.sampleRate; config_.source.raw_format=metadata.settings.format;
    config_.source.center_frequency=metadata.settings.centerFrequency;
    config_.source.raw_center_frequency=metadata.settings.centerFrequency;
    rebuildSource(); return engine_ != nullptr;
}
void AppController::seekPlayback(double seconds) {
    if (!engine_ || sourceIndex() != 1 || !std::isfinite(seconds)) return;
    if (recordingAudio() || recordingIq()) { emit errorOccurred(uiText("录音过程中请先停止录制再跳转，以保持文件时间连续")); return; }
    if (!engine_->seek(std::clamp(seconds, 0.0, std::max(0.0, playbackDuration())))) emit errorOccurred(uiText("回放位置跳转失败"));
    frameCoalescer_.reset();
    if (spectrumItem_) spectrumItem_->clearHistory(); refreshStats();
}

} // namespace sdrx
