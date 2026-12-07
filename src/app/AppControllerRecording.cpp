#include "app/UiText.h"
#include "app/AppController.h"
#include "app/AppControllerUtils.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QUuid>
#include <QSaveFile>

namespace sdrx {
using namespace controller_detail;

QVariantMap AppController::replayState() const {
    return {{"enabled",replayEnabled_},{"seconds",engine_ ? engine_->historySeconds() : 0.},{"file",replayFile_}};
}
void AppController::enableReplay(bool enable) {
    replayEnabled_=enable && engine_; if (engine_) engine_->enableHistory(replayEnabled_);
    emit statsChanged();
}
bool AppController::saveReplay() {
    if (!engine_ || !replayEnabled_) return false;
    auto clip=engine_->snapshotHistory();
    if (clip.iq.empty()) return false;
    if (!QDir().mkpath(recordingDirectory())) { emit errorOccurred(uiText("无法创建回放目录")); return false; }
    const QString path=QDir(recordingDirectory()).filePath("replay_"+QUuid::createUuid().toString(QUuid::Id128)+".wav");
    std::ostringstream header(std::ios::binary|std::ios::out);
    // IQ is already conditioned in sourceLoop; the saved metadata describes it.
    const auto bytes=clip.iq.size()*sizeof(cf32);
    wav_detail::writeHeader(header,quint32(std::lround(clip.rate)),2,clip.center,bytes,true,inputProcessing(),WavEncoding::Float32);
    const auto prefix=header.str(); QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(prefix.data(),prefix.size())!=qint64(prefix.size()) ||
        out.write(reinterpret_cast<const char*>(clip.iq.data()),qint64(bytes))!=qint64(bytes) || !out.commit()) {
        emit errorOccurred(out.errorString()); return false;
    }
    replayFile_=path; emit statsChanged(); return true;
}
void AppController::playReplay() {
    if (!replayFile_.isEmpty() && !recordingIq() && !recordingAudio()) loadWavFile(QUrl::fromLocalFile(replayFile_));
}
bool AppController::setDailyIqSchedule(int minute, int seconds) {
    return configureDaily(minute,seconds,{},127);
}
bool AppController::setDecoderPort(int port) {
    if (!udpMonitor_.configure(feeds_->audio,port)) { emit errorOccurred(uiText("UDP 音频输出无法启动")); return false; }
    config_.recording.udp_port=port; scheduleSave(); emit settingsChanged(); return true;
}
bool AppController::configureDaily(int minute,int seconds,const QString& frequency,int weekdays) {
    double hz=0;
    if (minute < -1 || minute >= 1440 || seconds < 1 || seconds > 86400 || weekdays<1 || weekdays>127 ||
        (!frequency.trimmed().isEmpty() && !parseFrequency(frequency,&hz))) { emit errorOccurred(uiText("计划的频率、星期或时间无效")); return false; }
    if (daily_ && !daily_->deadlineMs) finishDaily(uiText("计划已取消"));
    config_.recording.daily_hz=hz; config_.recording.daily_days=weekdays;
    config_.recording.daily_minute = minute;
    config_.recording.daily_seconds = seconds;
    scheduleSave(); emit settingsChanged();
    if (minute>=0) dailyTick();
    return true;
}
void AppController::cancelDailyForSourceChange() {
    if (daily_) finishDaily(uiText("计划中止：信号源改变或停止"));
}
bool AppController::scheduleUtcWindow(const QString& start,const QString& end,const QString& frequency) {
    const auto a=QDateTime::fromString(start,Qt::ISODate), b=QDateTime::fromString(end,Qt::ISODate);
    const auto first=a.toMSecsSinceEpoch(), last=b.toMSecsSinceEpoch(); double hz=0;
    if (!a.isValid() || !b.isValid() || !start.endsWith('Z') || !end.endsWith('Z') || first<=0 || last<=first ||
        last-first>86400000 || last<=QDateTime::currentMSecsSinceEpoch() || !parseFrequency(frequency,&hz)) {
        emit errorOccurred(uiText("需要有效的 UTC 起止时间（Z）、目标频率和不超过 24 小时的时段")); return false;
    }
    auto& r=config_.recording;
    if (r.once_start_ms || (daily_ && daily_->deadlineMs)) { emit errorOccurred(uiText("请先取消已有的一次性计划")); return false; }
    r.once_start_ms=first; r.once_end_ms=last; r.once_hz=hz;
    saveNow(); emit settingsChanged(); dailyTick(); return true;
}
void AppController::cancelUtcWindow() {
    auto& r=config_.recording; r.once_start_ms=r.once_end_ms=0; r.once_hz=0;
    if (daily_ && daily_->deadlineMs) finishDaily(uiText("计划已取消"));
    saveNow(); emit settingsChanged();
}
void AppController::finishDaily(const QString& message) {
    if (!daily_) return;
    const auto run=*daily_;
    if (engine_ && run.generation==engineGeneration_) {
        if (run.recording) { iqLimitTimer_.stop(); engine_->stopIqRecording(); }
        if (run.tuned) { setCenterFrequency(run.center); setTunedOffset(run.offset); setViewOffset(run.view); }
        daily_.reset();
        if (!run.wasRunning) stop(); else refreshStats();
    } else daily_.reset();
    recordingStatus_=message; emit recordingChanged();
}
void AppController::dailyTick() {
    const auto now=QDateTime::currentDateTime(); const auto ms=now.toMSecsSinceEpoch();
    auto& rec=config_.recording; const auto day=now.date().toString(Qt::ISODate).toStdString();
    const bool due=rec.daily_minute==now.time().hour()*60+now.time().minute() && rec.daily_last_date!=day && (rec.daily_days & (1<<(now.date().dayOfWeek()-1)));
    const bool window=rec.once_start_ms>0 && ms>=rec.once_start_ms;
    qint64 deadline=window ? rec.once_end_ms : 0;
    const bool inWindow=window && deadline>ms;
    const double hz=inWindow ? rec.once_hz : rec.daily_hz;
    if (window || due) {
        if (window) {rec.once_start_ms=rec.once_end_ms=0; rec.once_hz=0;}
        if (due) rec.daily_last_date=day;
        saveNow(); emit settingsChanged();
        if (window && !inWindow && !daily_) { recordingStatus_=uiText("一次性计划已过期"); emit recordingChanged(); }
    }
    if (!daily_) {
        if (!due && !inWindow) return;
        if (recordingIq() || recordingAudio() || scanning_ || pass_ || followingP25() || bankActive() || burstArmed_ || ptt_!=Ptt::Idle || iqScheduleTimer_.isActive()) {
            recordingStatus_=uiText("计划跳过：接收机正在执行其他任务"); emit recordingChanged(); return;
        }
        const bool was=running_;
        if (!was) start();
        if (!running_) { if (!was) stop(); recordingStatus_=uiText("计划未能启动接收机"); emit recordingChanged(); return; }
        daily_.emplace(DailyRun{was,false,false,centerFrequency(),tunedOffset(),viewOffset(),engineGeneration_}); daily_->age.start();
        daily_->targetHz=hz; daily_->deadlineMs=inWindow ? deadline : 0;
    }
    if (daily_->generation!=engineGeneration_ || !running_ || ptt_!=Ptt::Idle) { finishDaily(uiText("计划中止：信号源改变或停止")); return; }
    if (daily_->deadlineMs && ms>=daily_->deadlineMs) { finishDaily(uiText("计划录制已结束")); return; }
    if (daily_->recording) { if (!recordingIq()) finishDaily(uiText("计划录制已结束")); return; }
    if (daily_->age.elapsed()>30000 || recordingAudio() || recordingIq() || scanning_ || pass_) { finishDaily(uiText("计划中止：等待数据超时或接收机忙")); return; }
    if (!receiveReady() || !lastStats_.samplesRead) return;
    if (!daily_->tuned) {
        daily_->tuned=true;
        if (daily_->targetHz && !tuneTo(daily_->targetHz)) { finishDaily(uiText("计划调谐失败")); return; }
        daily_->baseline=lastStats_.samplesRead; return;
    }
    if (lastStats_.samplesRead==daily_->baseline) return;
    const auto path=recordingFilePath("iq",centerFrequency());
    if (!prepareRecording() || !engine_->startIqRecording(fsPath(path),false)) { finishDaily(uiText("计划录制未能开始")); return; }
    daily_->recording=true;
    const auto remaining=daily_->deadlineMs ? daily_->deadlineMs-QDateTime::currentMSecsSinceEpoch() : rec.daily_seconds*1000;
    if (remaining<=0) { finishDaily(uiText("计划录制已结束")); return; }
    iqLimitTimer_.start(int(std::min<qint64>(remaining,86400000))); recordingStatus_=path; refreshStats(); emit recordingChanged();
}
void AppController::initializeRecordingTimers() {
    if (config_.recording.udp_port) setDecoderPort(config_.recording.udp_port);
    connect(&dailyTimer_, &QTimer::timeout, this, &AppController::dailyTick);
    dailyTimer_.start(1000);
    iqScheduleTimer_.setSingleShot(true);
    iqScheduleTimer_.setTimerType(Qt::PreciseTimer);
    iqLimitTimer_.setSingleShot(true);
    iqLimitTimer_.setTimerType(Qt::PreciseTimer);
    connect(&iqScheduleTimer_, &QTimer::timeout, this, [this] {
        if (!receiveReady()) {
            pendingIqLimit_ = 0;
            recordingStatus_ = QStringLiteral("定时 IQ 录制未开始：信号源未就绪");
            emit errorOccurred(recordingStatus());
            emit recordingChanged();
        } else if (!recordingIq()) toggleIqRecording();
    });
    connect(&iqLimitTimer_, &QTimer::timeout, this, [this] {
        if (daily_ && daily_->recording) { finishDaily(uiText("计划录制已结束")); return; }
        if (recordingIq()) toggleIqRecording();
    });
}
void AppController::updateRecordingTimers() {
    if (!recordingIq()) iqLimitTimer_.stop();
}
QVariantMap AppController::recordingProgress() const {
    const auto status = [](const RecordingProgress& progress) {
        return QVariantMap{{"bytes", static_cast<double>(progress.bytes)},
            {"seconds", progress.seconds}, {"dropped", static_cast<double>(progress.droppedFrames)}};
    };
    return {{"iq", status(lastStats_.iqProgress)}, {"audio", status(lastStats_.audioProgress)},
        {"dailyActive",bool(daily_)},{"preIQ",lastStats_.iqPrerollSeconds},{"preAudio",lastStats_.audioPrerollSeconds},
        {"onceActive",daily_ && daily_->deadlineMs!=0},
        {"displayGuard",lastStats_.displayGuard},{"udpPackets",double(udpMonitor_.packets.load())},{"udpErrors",double(udpMonitor_.errors.load())},{"udpSkipped",double(udpMonitor_.skipped.load())},
        {"startIn", iqScheduleTimer_.isActive() ? (iqScheduleTimer_.remainingTime() + 999) / 1000 : -1},
        {"stopIn", iqLimitTimer_.isActive() ? (iqLimitTimer_.remainingTime() + 999) / 1000 : -1},
        {"gateOpen", lastStats_.audioGateOpen}, {"limit", iqLimitTimer_.isActive() ? iqLimitTimer_.interval() / 1000 : 0}};
}
bool AppController::scheduleIqRecording(int delaySeconds) {
    if (daily_ || recordingIq() || delaySeconds < 1 || delaySeconds > 86400 || config_.recording.iq_duration_seconds <= 0) {
        emit errorOccurred(uiText("请先设置大于零的 IQ 录制时长，再安排定时录制"));
        return false;
    }
    pendingIqLimit_ = config_.recording.iq_duration_seconds;
    iqScheduleTimer_.start(delaySeconds * 1000);
    recordingStatus_ = QStringLiteral("已安排 IQ 定时录制");
    emit recordingChanged();
    emit statsChanged();
    return true;
}
void AppController::cancelIqSchedule() {
    if (!iqScheduleTimer_.isActive()) return;
    iqScheduleTimer_.stop();
    pendingIqLimit_ = 0;
    recordingStatus_ = QStringLiteral("已取消 IQ 定时录制");
    emit recordingChanged();
    emit statsChanged();
}

void AppController::applyRecordingOptions() {
    if (engine_) {
        engine_->setPreroll(config_.recording.pre_seconds,audioRoute(config_.recording.audio_route));
        engine_->setRecordingOptions(static_cast<std::uint64_t>(config_.recording.segment_mb) * 1024 * 1024,
                                    config_.recording.write_metadata, static_cast<WavEncoding>(config_.recording.iq_bits));
    }
}

QString AppController::recordingDirectory() const { return qstr(config_.recording_directory); }

bool AppController::setRecordingDirectory(const QUrl& url) {
    if (!url.isLocalFile()) { emit errorOccurred(uiText("请选择本地录制目录")); return false; }
    return setSetting(QStringLiteral("recording_directory"), url.toLocalFile());
}

QString AppController::recordingFilePath(const QString& prefix, double frequency) const {
    const auto timestamp = QDateTime::currentDateTimeUtc().toString("yyyyMMdd_HHmmss_zzz");
    return QDir(recordingDirectory()).filePath(QStringLiteral("%1_%2_%3Hz.%4").arg(prefix, timestamp).arg(qRound64(frequency))
        .arg(prefix == "iq" && config_.recording.sigmf ? "sigmf-data" : "wav"));
}

bool AppController::prepareRecording() {
    if (!running_) start();
    if (!running_) return false;
    if (QDir().mkpath(recordingDirectory())) return true;
    emit errorOccurred(uiText("无法创建录制目录，请检查路径和写入权限"));
    return false;
}

void AppController::toggleAudioRecording() {
    if (!engine_) { emit errorOccurred(uiText("请先选择有效信号源")); return; }
    if (recordingAudio()) { engine_->stopAudioRecording(); recordingStatus_ = QStringLiteral("音频录制已保存"); }
    else {
        if (networkSource() && !receiveReady()) { emit errorOccurred(uiText("请先连接服务器并等待 IQ 数据，再开始录制")); return; }
        if (!prepareRecording()) return;
        const auto route = audioRoute(config_.recording.audio_route);
        const double frequency = static_cast<int>(route) > 0 ? config_.auxiliary(static_cast<int>(route)).frequency : tunedFrequency();
        const QString path = recordingFilePath("audio_" + qstr(config_.recording.audio_route), frequency);
        if (!engine_->startAudioRecording(fsPath(path), route, config_.recording.audio_channels,
                static_cast<WavEncoding>(config_.recording.audio_bits), config_.recording.on_squelch)) { emit errorOccurred(uiText(engine_->lastError().c_str())); return; }
        recordingStatus_ = path;
    }
    refreshStats(); emit recordingChanged();
}
void AppController::toggleIqRecording() {
    if (daily_) { finishDaily(uiText("计划已取消")); return; }
    if (!engine_) { emit errorOccurred(uiText("请先选择有效信号源")); return; }
    if (recordingIq()) {
        iqLimitTimer_.stop();
        engine_->stopIqRecording();
        recordingStatus_ = QStringLiteral("IQ 录制已保存");
    }
    else {
        if (networkSource() && !receiveReady()) { emit errorOccurred(uiText("请先连接服务器并等待 IQ 数据，再开始录制")); return; }
        if (!prepareRecording()) return;
        const int limit = iqScheduleTimer_.isActive() || pendingIqLimit_ == 0
            ? config_.recording.iq_duration_seconds : pendingIqLimit_;
        cancelIqSchedule();
        pendingIqLimit_ = 0;
        const QString path = recordingFilePath("iq", centerFrequency());
        if (!engine_->startIqRecording(fsPath(path))) { emit errorOccurred(uiText(engine_->lastError().c_str())); return; }
        if (limit > 0) iqLimitTimer_.start(limit * 1000);
        recordingStatus_ = path;
    }
    refreshStats(); emit recordingChanged();
}
void AppController::openRecordingFolder() {
    if (!QDir().mkpath(recordingDirectory())) { emit errorOccurred(uiText("无法创建录制目录")); return; }
    QDesktopServices::openUrl(QUrl::fromLocalFile(recordingDirectory()));
}

} // namespace sdrx
