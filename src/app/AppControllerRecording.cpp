#include "app/UiText.h"
#include "app/AppController.h"
#include "app/GeoService.h"
#include "app/AppControllerUtils.h"

#include <QDateTime>
#include <QtConcurrentRun>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QUuid>
#include <QSaveFile>

namespace sdrx {
using namespace controller_detail;

QVariantMap AppController::replayState() const {
    return {{"enabled",replayEnabled_},{"busy",bool(replayCancel_)},{"seconds",engine_ ? engine_->historySeconds() : 0.},{"file",replayFile_}};
}
void AppController::enableReplay(bool enable) {
    if (!enable) cancelReplayExport();
    replayEnabled_=enable && engine_; if (engine_) engine_->enableHistory(replayEnabled_);
    emit statsChanged();
}
void AppController::cancelReplayExport() {
    if (replayCancel_) *replayCancel_=true;
}
bool AppController::saveReplay() {
    if (!engine_ || !replayEnabled_ || replayCancel_) return false;
    auto clip=engine_->freezeHistory();
    if (!clip.count || !clip.first) return false;
    const QString directory=recordingDirectory();
    const QString path=QDir(directory).filePath("replay_"+QUuid::createUuid().toString(QUuid::Id128)+".wav");
    const auto cancel=replayCancel_=std::make_shared<std::atomic_bool>(false);
    const auto version=engineGeneration_;
    auto watcher=new QFutureWatcher<QString>(this);
    connect(watcher,&QFutureWatcher<QString>::finished,this,[this,watcher,cancel,version,path] {
        watcher->deleteLater();
        if (replayCancel_!=cancel) return;
        replayCancel_.reset();
        if (!*cancel && version==engineGeneration_) {
            const auto error=watcher->result();
            if (error.isEmpty()) replayFile_=path;
            else emit errorOccurred(error);
        }
        emit statsChanged();
    });
    watcher->setFuture(QtConcurrent::run([clip=std::move(clip),path,directory,cancel]() -> QString {
        if (*cancel) return {};
        if (!QDir().mkpath(directory)) return uiText("无法创建回放目录");
        std::ostringstream header(std::ios::binary|std::ios::out);
        const RecordingEvent first{0,0,*clip.first};
        const auto trailer=wav_detail::timelineChunk(std::span(&first,1));
        wav_detail::writeHeader(header,quint32(std::lround(clip.rate)),2,clip.center,clip.count*sizeof(cf32),
                                true,first.rf.processing,WavEncoding::Float32,&first.rf,0,0,trailer.size());
        const auto prefix=header.str();
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(prefix.data(),prefix.size())!=qint64(prefix.size())) return out.errorString();
        if (!clip.visit([&](std::span<const cf32> block) {
                return !*cancel && out.write(reinterpret_cast<const char*>(block.data()),block.size_bytes())==qint64(block.size_bytes());
            }) || *cancel || out.write(trailer.data(),trailer.size())!=qint64(trailer.size())) {
            auto error=out.errorString();out.cancelWriting();return error;
        }
        if (*cancel) {out.cancelWriting();return {};}
        return out.commit() ? QString{} : out.errorString();
    }));
    emit statsChanged();return true;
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
namespace {
using Rec=RecordingConfig;
RecordingTask* task(Rec& r,bool once) {
    const auto& id=once ? r.once_id : r.daily_id;
    for (auto& j:r.jobs) if (j.id==id && j.once==once) return &j;
    return nullptr;
}
void queueTask(Rec& r,bool once,const std::string& source,qint64 start,qint64 end,qint64 now) {
    while (r.jobs.size()>=32) {
        auto old=std::find_if(r.jobs.begin(),r.jobs.end(),[&](auto& j){return j.id!=r.once_id && j.id!=r.daily_id;});
        if (old==r.jobs.end()) return;
        r.jobs.erase(old);
    }
    RecordingTask j;
    j.id=QUuid::createUuid().toString(QUuid::Id128).toStdString();
    j.once=once; j.state="queued"; j.source=source; j.hz=once ? r.once_hz : r.daily_hz;
    j.startMs=start; j.endMs=end; j.changedMs=now;
    (once ? r.once_id : r.daily_id)=j.id;
    r.jobs.push_back(std::move(j));
}
qint64 dailyStart(const Rec& r,QDate date) {
    if (r.daily_minute<0 || !(r.daily_days & (1<<(date.dayOfWeek()-1)))) return 0;
    // Reconstruct from the local date, including across a change of UTC offset.
    const QDateTime t(date,QTime(r.daily_minute/60,r.daily_minute%60));
    return t.isValid() ? t.toMSecsSinceEpoch() : 0;
}
void queueNextDay(Rec& r,qint64 now,bool includeMinute) {
    if (r.daily_minute<0 || !r.daily_id.empty()) return;
    auto local=QDateTime::fromMSecsSinceEpoch(now);
    // On wake the next recurring window may already have started yesterday.
    // An explicitly edited plan only starts immediately in the selected minute.
    for (int i=includeMinute ? 0 : -1;i<=7;++i) {
        auto d=local.date().addDays(i);
        if (r.daily_last_date==d.toString(Qt::ISODate).toStdString()) continue;
        auto t=dailyStart(r,d);
        if (!t) continue;
        if (t<now && includeMinute && now-t<60000) t=now;
        const auto end=t+1000LL*r.daily_seconds;
        if ((includeMinute && t<now) || end<=now) continue;
        queueTask(r,false,r.daily_source,t,end,now); break;
    }
}
void closeTask(Rec& r,bool once,qint64 ms,const char* state,const QString& detail,bool next=true) {
    if (auto* j=task(r,once)) {
        j->state=state; j->changedMs=ms; j->detail=detail.toStdString();
        if (!once && ms>=j->startMs)
            r.daily_last_date=QDateTime::fromMSecsSinceEpoch(j->startMs).date().toString(Qt::ISODate).toStdString();
    }
    if (once) {
        r.once_id.clear(); r.once_start_ms=r.once_end_ms=0; r.once_hz=0;
    } else {
        r.daily_id.clear();
        if (next) queueNextDay(r,ms,false);
    }
}
QString stateLabel(const std::string& state) {
    if (state=="queued") return uiText("排队");
    if (state=="waiting") return uiText("等待有效 IQ");
    if (state=="recording") return uiText("录制中");
    if (state=="conflict") return uiText("冲突，窗口内重试");
    if (state=="expired") return uiText("已过期");
    if (state=="completed") return uiText("已结束");
    if (state=="cancelled") return uiText("已取消");
    return uiText("未完成");
}
}
QString AppController::missionSourceIdentity() const {
    const auto& s=config_.source;
    auto endpoint=[](const auto& cfg){return cfg.host+":"+std::to_string(cfg.port);};
    std::string key;
    switch (sourceIndex()) {
    case 0: key=s.demo_mode; break;
    case 1: key=s.wav_path+"|"+s.file_type+"|"+std::to_string(s.file_capture)+"|"+std::to_string(s.file_channel); break;
    case 2: key=s.device_args+"|"+std::to_string(s.frontend.channel); break;
    case 3: key=endpoint(s.rtlTcp); break;
    case 4: key=endpoint(s.spyServer); break;
    case 5: key=endpoint(s.rfspace); break;
    case 6: key=s.audioIq.inputId; break;
    case 7: key=std::to_string(s.aorIq.serialPort); break;
    case 8: key=s.funcube.inputId; break;
    case 9: key=s.funcubePlus.inputId; break;
    case 10: key=endpoint(s.kiwi); break;
    case 11: key=endpoint(s.udp); break;
    case 12: key=endpoint(s.remoteIq); break;
    }
    return QString::fromStdString(key);
}
std::string AppController::recordingSourceKey() const {
    const auto key=missionSourceIdentity().toStdString();
    // Keep private host names, serials and full paths out of the calendar.
    return sourceId().toStdString()+":"+QCryptographicHash::hash(QByteArray::fromStdString(key),QCryptographicHash::Sha256).toHex().toStdString();
}
QVariantList AppController::recordingJobs() const {
    QVariantList result;
    for (const auto& j:config_.recording.jobs) {
        const auto start=QDateTime::fromMSecsSinceEpoch(j.startMs).toUTC().toString(Qt::ISODate);
        const auto end=QDateTime::fromMSecsSinceEpoch(j.endMs).toUTC().toString(Qt::ISODate);
        result.prepend(QVariantMap{{"id",qstr(j.id)},{"once",j.once},{"source",qstr(j.source).section(':',0,0)},
            {"input",qstr(j.source).section(':',1).left(8)},{"hz",j.hz},{"start",start},{"end",end},
            {"state",qstr(j.state)},{"label",stateLabel(j.state)},{"detail",qstr(j.detail)},{"file",qstr(j.file)},
            {"conflict",j.conflicted},{"changed",j.changedMs},{"started",j.startedMs}});
    }
    return result;
}
QString AppController::previewScheduleOverlap(const QString& start,const QString& end,int minute,int seconds,int days) const {
    const auto a=QDateTime::fromString(start,Qt::ISODate),b=QDateTime::fromString(end,Qt::ISODate);
    if (!a.isValid() || !b.isValid() || !start.endsWith('Z') || !end.endsWith('Z') || b<=a ||
        a.msecsTo(b)>86400000 || minute<0 || minute>=1440 || seconds<=0 || seconds>86400 || days<1 || days>127) return {};
    Rec draft;
    draft.daily_minute=minute; draft.daily_days=days;
    const auto first=a.toMSecsSinceEpoch(),last=b.toMSecsSinceEpoch();
    const auto local=a.toLocalTime().date();
    for (int i=-1;i<=2;++i) {
        const auto t=dailyStart(draft,local.addDays(i));
        if (t && t<last && t+1000LL*seconds>first)
            return uiText("计划时段重叠。先保留正在录制的任务，同时到点时 UTC 优先，其余任务在剩余窗口内重试。");
    }
    return {};
}
QString AppController::scheduleOverlap() const {
    const auto& r=config_.recording;
    if (!r.once_start_ms || r.daily_minute<0) return {};
    auto utc=[](qint64 ms){return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs);};
    return previewScheduleOverlap(utc(r.once_start_ms),utc(r.once_end_ms),r.daily_minute,r.daily_seconds,r.daily_days);
}
bool AppController::configureDaily(int minute,int seconds,const QString& frequency,int weekdays) {
    double hz=0;
    if (minute < -1 || minute >= 1440 || seconds < 1 || seconds > 86400 || weekdays<1 || weekdays>127 ||
        (!frequency.trimmed().isEmpty() && !parseFrequency(frequency,&hz))) { emit errorOccurred(uiText("计划的频率、星期或时间无效")); return false; }
    if (geo_ && minute>=0 && geo_->conflictsDaily(minute,seconds,weekdays)) {
        emit errorOccurred(uiText("与无线电任务中心的接收窗口重叠"));return false;
    }
    auto& r=config_.recording;
    const auto ms=QDateTime::currentMSecsSinceEpoch();
    r.daily_minute=-1;
    if (daily_ && !daily_->once) finishDaily(uiText("计划已取消"));
    else if (task(r,false)) closeTask(r,false,ms,"cancelled",uiText("计划已取消"),false);
    r.daily_hz=hz; r.daily_days=weekdays; r.daily_minute=minute; r.daily_seconds=seconds;
    r.daily_last_date.clear(); r.daily_source=recordingSourceKey();
    queueNextDay(r,ms,true);
    saveNow(); emit settingsChanged();
    if (minute>=0) dailyTick();
    return true;
}
void AppController::cancelDailyForSourceChange() {
    if (daily_) finishDaily(uiText("计划中止：信号源改变或停止"),"interrupted");
}
bool AppController::scheduleUtcWindow(const QString& start,const QString& end,const QString& frequency) {
    const auto a=QDateTime::fromString(start,Qt::ISODate), b=QDateTime::fromString(end,Qt::ISODate);
    const auto first=a.toMSecsSinceEpoch(), last=b.toMSecsSinceEpoch(), ms=QDateTime::currentMSecsSinceEpoch();
    double hz=0;
    if (!a.isValid() || !b.isValid() || !start.endsWith('Z') || !end.endsWith('Z') || first<=0 || last<=first ||
        last-first>86400000 || last<=ms || !parseFrequency(frequency,&hz)) {
        emit errorOccurred(uiText("需要有效的 UTC 起止时间（Z）、目标频率和不超过 24 小时的时段")); return false;
    }
    auto& r=config_.recording;
    if (r.once_start_ms || (daily_ && daily_->once)) { emit errorOccurred(uiText("请先取消已有的一次性计划")); return false; }
    if (geo_ && geo_->reserved(first,last)) { emit errorOccurred(uiText("与无线电任务中心的接收窗口重叠"));return false; }
    r.once_start_ms=first; r.once_end_ms=last; r.once_hz=hz;
    queueTask(r,true,recordingSourceKey(),first,last,ms);
    saveNow(); emit settingsChanged(); dailyTick(); return true;
}
void AppController::cancelUtcWindow() {
    if (daily_ && daily_->once) { finishDaily(uiText("计划已取消")); return; }
    closeTask(config_.recording,true,QDateTime::currentMSecsSinceEpoch(),"cancelled",uiText("计划已取消"));
    saveNow(); emit settingsChanged();
}
void AppController::finishDaily(const QString& message,const char* state) {
    if (!daily_) return;
    const auto run=*daily_;
    auto result=message;
    if (engine_ && run.generation==engineGeneration_) {
        if (run.recording) {
            iqLimitTimer_.stop(); engine_->stopIqRecording();
            const auto final=engine_->stats();
            if (std::string_view(state)=="completed" && (!final.iqProgress.bytes || final.iqProgress.droppedFrames)) {
                state="failed"; result=uiText("任务未能写入完整的 IQ 数据，请检查录制目录和磁盘空间");
            }
        }
        if (run.tuned) {
            setCenterFrequency(run.center); setTunedOffset(run.offset); setViewOffset(run.view);
            if (std::abs(centerFrequency()-run.center)>.5 || std::abs(tunedOffset()-run.offset)>.5) {
                result=uiText("计划结束，未能恢复原调谐"); state="failed";
            }
        }
        daily_.reset();
        if (!run.wasRunning && !recordingAudio() && (run.recording || !recordingIq())) stop();
        else refreshStats();
    } else daily_.reset();
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if (std::string_view(state)=="conflict") {
        if (auto* job=task(config_.recording,run.once)) {
            job->state=state; job->conflicted=true; job->changedMs=now; job->detail=result.toStdString();
        }
    } else closeTask(config_.recording,run.once,now,state,result);
    recordingStatus_=result; saveNow(); emit settingsChanged(); emit recordingChanged();
}
void AppController::dailyTick() { dailyTickAt(QDateTime::currentMSecsSinceEpoch()); }
void AppController::dailyTickAt(qint64 ms) {
    auto& r=config_.recording;
    if (!daily_ && r.once_id.empty() && r.daily_id.empty()) return;
    if (daily_) {
        if (daily_->generation!=engineGeneration_ || !running_ || ptt_!=Ptt::Idle)
            finishDaily(uiText("计划中止：信号源改变或停止"),"interrupted");
        else if (daily_->deadlineMs && ms>=daily_->deadlineMs) {
            if (daily_->recording) finishDaily(uiText("计划录制已结束"),"completed");
            else finishDaily(uiText("窗口已过期，未收到有效 IQ"),"expired");
        } else if (daily_->recording && !recordingIq()) finishDaily(uiText("计划录制意外停止"),"interrupted");
    }
    bool changed=false;
    // Never consume an overlapping window on arrival. A live recording owns
    // the receiver until it stops. UTC wins when both jobs become due together.
    for (bool once:{true,false}) {
        auto* job=task(r,once);
        if (!job || ms<job->startMs || (daily_ && daily_->id==job->id)) continue;
        if (ms>=job->endMs) {
            const QString msg=uiText("计划时段已过期");
            closeTask(r,once,ms,"expired",msg);
            if (!daily_ && !recordingIq() && !recordingAudio()) recordingStatus_=msg;
            changed=true; continue;
        }
        const bool wrongSource=job->source!=recordingSourceKey();
        if (daily_ || (geo_ && geo_->automated()) || wrongSource || recordingIq() || recordingAudio() || scanning_ || pass_ || followingP25() ||
            bankActive() || burstArmed_ || ptt_!=Ptt::Idle || txBusy_ || iqScheduleTimer_.isActive() || reconnectPending()) {
            const auto detail=wrongSource ? uiText("等待原信号源") : uiText("接收机忙，保留剩余时段");
            if (job->state!="conflict" || job->detail!=detail.toStdString()) {
                job->state="conflict"; job->changedMs=ms; job->conflicted=true;
                job->detail=detail.toStdString(); changed=true;
            }
            continue;
        }
        const bool was=running_;
        const auto center=centerFrequency(), offset=tunedOffset(), view=viewOffset();
        if (!was) start();
        if (!running_) {
            if (!was) stop();
            recordingStatus_=uiText("计划未能启动接收机");
            closeTask(r,once,ms,"failed",recordingStatus_); changed=true; continue;
        }
        auto& run=daily_.emplace();
        run.wasRunning=was; run.center=center; run.offset=offset; run.view=view;
        run.generation=engineGeneration_; run.age.start(); run.once=once; run.id=job->id;
        run.targetHz=job->hz;
        // A regular daily run is timed from its first valid IQ. A late retry
        // and a UTC pass always stop at the original wall-clock deadline.
        if (once || job->conflicted || job->startedMs || ms-job->startMs>1000) run.deadlineMs=job->endMs;
        if (!once) r.daily_last_date=QDateTime::fromMSecsSinceEpoch(job->startMs).date().toString(Qt::ISODate).toStdString();
        job->state="waiting"; job->changedMs=ms; job->detail.clear(); changed=true;
    }
    if (changed) { saveNow(); emit settingsChanged(); emit recordingChanged(); }
    if (!daily_ || daily_->recording) return;
    if (daily_->age.elapsed()>30000 || recordingAudio() || recordingIq() || scanning_ || pass_) {
        finishDaily(uiText("计划中止：等待数据超时或接收机忙"),"failed"); return;
    }
    if (!receiveReady() || !lastStats_.samplesRead) return;
    if (!daily_->tuned) {
        daily_->tuned=true;
        if (daily_->targetHz && !tuneTo(daily_->targetHz)) { finishDaily(uiText("计划调谐失败"),"failed"); return; }
        daily_->baseline=engine_->stats().samplesRead; return;
    }
    if (lastStats_.samplesRead<=daily_->baseline) return;
    if (daily_->targetHz && std::abs(tunedFrequency()-daily_->targetHz)>.5) {
        finishDaily(uiText("计划调谐失败"),"failed"); return;
    }
    const auto path=recordingFilePath("iq",centerFrequency());
    if (!prepareRecording() || !engine_->startIqRecording(fsPath(path),false)) { finishDaily(uiText("计划录制未能开始"),"failed"); return; }
    daily_->recording=true;
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if (!daily_->deadlineMs) daily_->deadlineMs=now+r.daily_seconds*1000LL;
    const auto remaining=daily_->deadlineMs-now;
    if (remaining<=0) { finishDaily(uiText("计划时段已过期"),"expired"); return; }
    if (auto* job=task(r,daily_->once)) {
        job->startedMs=job->changedMs=now; job->state="recording"; job->file=path.toStdString();
    }
    iqLimitTimer_.start(int(std::min<qint64>(remaining,86400000)));
    recordingStatus_=path; saveNow(); refreshStats(); emit settingsChanged(); emit recordingChanged();
}
void AppController::initializeRecordingTimers() {
    if (config_.recording.udp_port) setDecoderPort(config_.recording.udp_port);
    connect(&dailyTimer_, &QTimer::timeout, this, &AppController::dailyTick);
    // Migrate profiles that predate bound input IDs and recover unfinished
    // tasks from a previous process only while the original window is open.
    auto& r=config_.recording;
    const auto now=QDateTime::currentMSecsSinceEpoch();
    auto* once=task(r,true);
    if (!r.once_start_ms) r.once_id.clear();
    else if (!once || once->startMs!=r.once_start_ms || once->endMs!=r.once_end_ms || once->hz!=r.once_hz)
        queueTask(r,true,recordingSourceKey(),r.once_start_ms,r.once_end_ms,now);
    auto* day=task(r,false);
    if (r.daily_minute<0) r.daily_id.clear();
    else if (!day || day->hz!=r.daily_hz || day->endMs-day->startMs!=1000LL*r.daily_seconds) {
        if (r.daily_source.empty()) r.daily_source=recordingSourceKey();
        r.daily_id.clear(); queueNextDay(r,now,true);
    }
    for (bool utc:{true,false}) if (auto* j=task(r,utc)) {
        if (j->state=="recording" || j->state=="waiting") {
            j->state="queued"; j->conflicted=true; j->detail=uiText("重启后等待恢复").toStdString();
        }
    }
    dailyTimer_.setTimerType(Qt::PreciseTimer);
    dailyTimer_.start(200);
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
        if (daily_ && daily_->recording) { finishDaily(uiText("计划录制已结束"),"completed"); return; }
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
    auto iq=status(lastStats_.iqProgress);
    iq["unknownGaps"]=qulonglong(lastStats_.iqProgress.unknownGaps);
    return {{"iq", iq}, {"audio", status(lastStats_.audioProgress)},
        {"dailyActive",bool(daily_)},{"preIQ",lastStats_.iqPrerollSeconds},{"preAudio",lastStats_.audioPrerollSeconds},
        {"onceActive",daily_ && daily_->once},
        {"udpQueueMs",double(udpMonitor_.queueUs.load())/1000.},
        {"displayGuard",lastStats_.displayGuard},{"udpPackets",double(udpMonitor_.packets.load())},{"udpErrors",double(udpMonitor_.errors.load())},{"udpSkipped",double(udpMonitor_.skipped.load())},
        {"startIn", iqScheduleTimer_.isActive() ? (iqScheduleTimer_.remainingTime() + 999) / 1000 : -1},
        {"stopIn", iqLimitTimer_.isActive() ? (iqLimitTimer_.remainingTime() + 999) / 1000 : -1},
        {"gateOpen", lastStats_.audioGateOpen}, {"limit", iqLimitTimer_.isActive() ? iqLimitTimer_.interval() / 1000 : 0}};
}
bool AppController::scheduleIqRecording(int delaySeconds) {
    const auto start=QDateTime::currentMSecsSinceEpoch()+1000LL*delaySeconds;
    if (geo_ && geo_->reserved(start,start+1000LL*config_.recording.iq_duration_seconds)) {
        emit errorOccurred(uiText("与无线电任务中心的接收窗口重叠"));return false;
    }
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
    // A manual recording requested during acquisition must start at the
    // operator's original tuning, before the calendar gets a chance to restore it.
    if (!recordingAudio() && daily_ && !daily_->recording)
        finishDaily(uiText("接收机忙，保留剩余时段"),"conflict");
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
