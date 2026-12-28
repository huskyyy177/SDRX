// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/UiText.h"
#include "app/GeoService.h"
#include "app/AppController.h"
#include "radio/NativeChannel.h"
#include "radio/Rotator.h"
#include "radio/SignalAnalysis.h"
#include <QDateTime>
#include <QDir>
#include <QStorageInfo>
#include <QTimeZone>
#include <QUuid>
#include <algorithm>
#include <cmath>

namespace sdrx {
namespace {
qint64 now() {return QDateTime::currentMSecsSinceEpoch();}
QString iso(qint64 t) {return QDateTime::fromMSecsSinceEpoch(t,QTimeZone::UTC).toString(Qt::ISODateWithMs);}
bool overlaps(const QVariantMap& row,qint64 start,qint64 end) {
    return row["start"].toLongLong()<end && row["end"].toLongLong()>start;
}
const radio::RxModule* decoderInfo(const QString& key) {
    for (const auto& m:radio::rxModules) if (key==m.id) return &m;
    return nullptr;
}
}

bool GeoService::reserved(qint64 start,qint64 end) const {
    if (overlaps(active_,start,end)) return true;
    return std::any_of(jobs_.cbegin(),jobs_.cend(),[&](const auto& j){return overlaps(j.toMap(),start,end);});
}
bool GeoService::conflictsDaily(int minute,int seconds,int days) const {
    auto conflict=[&](const QVariantMap& j) {
        return !j.isEmpty() && !app_.previewScheduleOverlap(iso(j["start"].toLongLong()),iso(j["end"].toLongLong()),
                                                            minute,seconds,days).isEmpty();
    };
    if (conflict(active_)) return true;
    return std::any_of(jobs_.cbegin(),jobs_.cend(),[&](const auto& j){return conflict(j.toMap());});
}
void GeoService::checkpoint() {
    if (active_.isEmpty()) settings_.remove("active");
    else settings_.setValue("active",active_);
    settings_.sync();
}
void GeoService::saveJobs() {
    settings_.setValue("jobs",jobs_);
    checkpoint();
    armWindow();
    emit jobsChanged();
}
// Wake on the actual window boundary. The lower-rate service timer is
// retained for progress, resource retries and wall-clock corrections.
void GeoService::armWindow() {
    window_.stop();
    if (closing_ || (!automated() && jobs_.isEmpty())) return;
    const qint64 due=automated() ? active_.value("end").toLongLong()
                                 : jobs_.first().toMap().value("start").toLongLong();
    window_.start(int(std::clamp<qint64>(due-now(),0,60000)));
}

bool GeoService::enqueue(QVariantMap job) {
    const auto start=job["start"].toLongLong(),end=job["end"].toLongLong();
    const auto hz=job["hz"].toDouble();
    const auto mode=job["mode"].toString(),key=job["decoder"].toString();
    const auto modeIndex=app_.demodModes().indexOf(mode);
    if (start<=0 || end<=now() || end<=start || end-start>86400000 || app_.sourceIndex()==1 ||
        !validReceiveFrequency(hz) || modeIndex<0 || modeIndex>=8 || jobs_.size()>=128) {
        message(uiText("请检查接收窗口、实时信号源、频率、解调模式和队列容量"));return false;
    }
    const auto* module=decoderInfo(key);
    if (!key.isEmpty() && key!="auto" && (!module || !radio::rxAvailable(module->kind))) {
        message(uiText("解码器不可用"));return false;
    }
    if (module && !app_.sampleRatePending() && app_.sampleRate()<module->minimumRate) {
        message(uiText("解码器至少需要 %1 Sa/s").arg(module->minimumRate));return false;
    }
    const auto& r=app_.config_.recording;
    const auto delay=app_.iqScheduleTimer_.remainingTime();
    const auto pending=now()+delay;
    if (reserved(start,end) || (r.once_start_ms<end && r.once_end_ms>start) ||
        (delay>=0 && pending<end && pending+1000LL*app_.pendingIqLimit_>start) ||
        !app_.previewScheduleOverlap(iso(start),iso(end),r.daily_minute,r.daily_seconds,r.daily_days).isEmpty()) {
        message(uiText("时段冲突 · 请取消重叠计划或选择其他时间"));return false;
    }
    const auto id=QUuid::createUuid().toString(QUuid::Id128);
    job["id"]=id;job["state"]="queued";
    job["source"]=app_.sourceId();
    job["createdUtc"]=iso(now());
    job["vfo"]=-1;
    job["band"]=app_.describeBand(hz).left(512);
    // Keep device selectors and endpoints private to the local profile.
    settings_.setValue("inputs/"+id,app_.missionSourceIdentity());
    jobs_<<job;
    std::stable_sort(jobs_.begin(),jobs_.end(),[](const auto& a,const auto& b){
        return a.toMap()["start"].toLongLong()<b.toMap()["start"].toLongLong();
    });
    saveJobs();
    if (settings_.status()!=QSettings::NoError) {
        jobs_.removeOne(job);settings_.remove("inputs/"+id);saveJobs();
        message(uiText("无法保存任务队列，请检查配置目录"));return false;
    }
    message(uiText("已排队 · 到点自动分配 VFO，请保持应用运行和信号源可用"));
    return true;
}

bool GeoService::schedule(int index,QString mode,QString decoder,bool audio,bool rotor,QString forecast) {
    if (!forecast.isEmpty() && forecast!=params_.value("forecastId")) {message(uiText("预报已更新，请重新选择窗口"));return false;}
    const auto p=prediction_["passes"].toList().value(index).toMap();
    if (computing() || p.isEmpty() || !p["end"].toLongLong()) {message(uiText("请选择有完整结束时间的过境"));return false;}
    auto job=params_;
    for (const auto& key:{"start","end","name","peak","aos","los","passInProgress","age"}) {
        if (p.contains(key)) job[key]=p[key];
    }
    job["kind"]="sat";job["mode"]=mode;job["decoder"]=decoder;job["audio"]=audio;job["rotor"]=rotor;
    return enqueue(job);
}

bool GeoService::plan(const QVariantMap& target,qint64 start,int seconds,QString mode,
                      QString decoder,bool audio,double width) {
    const auto hz=target["hz"].toDouble();
    if (start==0) start=now();
    if (seconds<2 || seconds>86400 || start<1 || start>now()+366LL*86400000 ||
        !(width==0 || (width>=100 && width<=8e7)) || target["kind"]=="sat") {
        message(uiText("请检查时长、带宽与开机时间。卫星请从过境预报选择窗口"));return false;
    }
    const auto name=target.value("id",app_.formatFrequency(hz)).toString().trimmed().left(96);
    const auto kind=target.value("kind","radio").toString().left(32);
    QVariantMap job{{"start",start},{"end",start+seconds*1000LL},{"hz",hz},{"name",name},
                    {"mode",mode},{"kind",kind},{"decoder",decoder},{"audio",audio},{"width",width}};
    const auto site=station();
    if (site.contains("lat")) {job["lat"]=site["lat"];job["lon"]=site["lon"];}
    if (target.contains("lat") && target.contains("lon")) {
        const double lat=target["lat"].toDouble(),lon=target["lon"].toDouble();
        if (!(std::abs(lat)<=90 && std::abs(lon)<=180)) {message(uiText("目标坐标无效"));return false;}
        job["targetLat"]=lat;job["targetLon"]=lon;
        if (!site.isEmpty()) job["look"]=app_.aircraftLook(site["lat"].toDouble(),site["lon"].toDouble(),
                                                         lat,lon,target["altFt"].toDouble());
    }
    if (target.contains("targetId")) job["targetId"]=target["targetId"].toString().left(96);
    if (target.contains("time")) job["targetTime"]=target["time"];
    if (target.contains("altFt")) job["targetAltFt"]=target["altFt"];
    if (target.contains("analysis")) job["discovery"]=target["analysis"];
    if (kind=="cfar") job["spectrumEvent"]=target["spectrumEvent"];
    if (kind=="discovery") {
        for (auto key:{"peakDb","snr","snrMethod","cfarHits","peakHz","observations","time","detectedWidth"})
            if (target.contains(key)) job[key]=target[key];
    }
    return enqueue(job);
}

void GeoService::cancel(int index) {
    if (index==-1 && automated()) {finish(uiText("手动取消"));return;}
    if (index<0 || index>=jobs_.size()) return;
    auto job=jobs_.takeAt(index).toMap();
    job["state"]="cancelled";job["result"]=uiText("排队期间取消");
    settings_.remove("inputs/"+job["id"].toString());
    saveJobs();saveReport(job);
}
bool GeoService::cancelMission(const QString& id) {
    if (id.isEmpty()) return false;
    if (automated() && active_["id"]==id) {cancel(-1);return true;}
    for (int i=0;i<jobs_.size();++i) if (jobs_.at(i).toMap()["id"]==id) {cancel(i);return true;}
    return false;
}

bool GeoService::acquire(qint64 t) {
    auto& c=app_;
    auto& j=active_;
    const auto binding="inputs/"+j["id"].toString();
    const bool sourceChanged=c.sourceId()!=j["source"].toString() ||
            (settings_.contains(binding) && settings_.value(binding).toString()!=c.missionSourceIdentity());
    const bool busy=c.daily_ || c.recordingIq() || c.recordingAudio() || c.scanning_ || c.pass_ || c.txBusy_ ||
        c.followingP25() || c.bankActive() || c.burstArmed_ || c.dual_ || c.reconnectPending() ||
        c.ptt_!=AppController::Ptt::Idle || (c.iqScheduleTimer_.isActive() &&
            t+c.iqScheduleTimer_.remainingTime()<j.value("end").toLongLong());
    if (sourceChanged || busy) {
        const auto reason=sourceChanged ? uiText("等待原接收源和设备") : uiText("接收机忙，窗口内重试");
        if (j["waiting"]!=reason) {j["waiting"]=reason;message(reason);emit jobsChanged();}
        return false;
    }
    j["wasRunning"]=c.running();
    if (!c.running()) c.start();
    generation_=c.engineGeneration_;
    j["started"]=t;j["startedUtc"]=iso(t);j["packets"]=0;
    if (!c.running() || !c.engine_) {finish(uiText("启动失败"));return false;}
    j["state"]="acquiring";
    j.remove("waiting");checkpoint();emit jobsChanged();
    message(uiText("等待接收数据"));
    return true;
}

bool GeoService::mount(QString decoder) {
    auto& c=app_;
    auto& job=active_;
    if (!c.engine_ || mounted_ || c.activeVfo()!=job["vfo"].toInt() || c.engine_->nativeChannel(c.activeVfo())) return false;
    QVariantMap options;
    if (decoder=="adsb" && job.contains("lat")) options={{"lat",job["lat"]},{"lon",job["lon"]}};
    if (!c.mountReceiver(decoder,false,45.45,170,false,options)) return false;
    mounted_=c.engine_->nativeChannel(c.activeVfo());
    if (!mounted_) return false;
    mounted_->followDoppler(job["kind"]=="sat");
    job["mounted"]=decoder;job["decoderStartedUtc"]=iso(now());
    job["actualMode"]=c.activeModeName();job["actualWidth"]=c.activeBandwidth();
    return true;
}

bool GeoService::prepare(qint64 t) {
    auto& c=app_;
    auto& j=active_;
    const auto hz=j["hz"].toDouble();
    const auto mode=j["mode"].toString();
    const bool satellite=j["kind"]=="sat";
    const auto key=j["decoder"].toString();
    const auto* module=decoderInfo(key);
    double width=j["width"].toDouble();
    if (!width) width=module && module->bandwidth>0 ? module->bandwidth : c.modeDefaultBandwidth(c.demodModes().indexOf(mode));
    if (!validReceiveFrequency(hz) || !c.demodModes().contains(mode) || width>c.maxBandwidthHz()+.01 ||
        (module && c.sampleRate()<module->minimumRate)) {finish(uiText("当前采样率或带宽无法执行任务"));return false;}
    const double trackedWidth=satellite && key=="auto" && c.sampleRate()>=64000 ? std::max(40000.,width) : width;
    const auto [lo,hi]=tuningRange(c.sampleRate(),trackedWidth,mode.toStdString());
    const auto offset=hz-c.centerFrequency();
    const auto margin=satellite ? hz*3e-5 : 0.;
    const bool inBand=offset>=lo+margin && offset<=hi-margin;
    // Never move the hardware LO out from under another VFO. A new slot
    // leaves an occupied primary decoder and its history intact.
    const bool occupied=bool(c.engine_->nativeChannel(0));
    auto wait=[&](const QString& reason) {
        if (j.value("waiting")!=reason) {
            j["waiting"]=reason;j["state"]="waiting";checkpoint();message(reason);emit jobsChanged();
        }
        return false;
    };
    if (!inBand && (occupied || c.config_.secondary.enabled || !c.config_.extraVfos.empty() ||
                    !c.freeTuning() || j["kind"]=="discovery"))
        return wait(uiText("等待目标回到采样窗口或释放占用的信道"));
    int vfo=0;
    if (inBand && (occupied || j["kind"]=="discovery" || c.activeVfo()!=0 || c.config_.secondary.enabled)) {
        for (int i=2;i<kMaxVfos;++i) if (!c.config_.hasVfo(i) && i!=c.trunkVoice_) {vfo=i;break;}
        if (!vfo) return wait(uiText("等待空闲的任务 VFO"));
    }
    if (!c.prepareRecording()) {finish(uiText("无法创建录制目录"));return false;}
    const QStorageInfo disk(c.recordingDirectory());
    const auto bytesPerSample=c.config_.recording.iq_bits==16 ? 4 : 8;
    const auto seconds=std::max(0.,(j["end"].toLongLong()-t)*.001);
    const auto preroll=j["kind"]=="discovery" ? c.lastStats_.iqPrerollSeconds : 0.;
    const auto audioBytes=j["audio"].toBool() ? 48000.*c.config_.recording.audio_channels*4.*seconds : 0.;
    const double required=c.sampleRate()*(seconds+preroll)*bytesPerSample+audioBytes;
    if (disk.isValid() && disk.isReady() && disk.bytesAvailable()>=0 && disk.bytesAvailable()<required+16*1024*1024) {
        finish(uiText("剩余磁盘容量无法保存整个 IQ 窗口"));return false;
    }
    j.remove("waiting");
    j["oldSelection"]=c.activeVfo();j["oldView"]=c.viewOffset();j["oldCenter"]=c.centerFrequency();
    j["oldMode"]=QString::fromStdString(c.config_.demod.mode);j["oldWidth"]=c.bandwidthHz();j["oldHz"]=c.tunedFrequency();
    j["vfo"]=vfo;
    if (vfo) {
        auto& v=c.config_.extraVfos[vfo];
        v.enabled=true;v.frequency=hz;v.mode=mode.toStdString();v.bandwidth_hz=width;
        j["temporary"]=true;
        if (!c.applyChannel(vfo,true)) {finish(uiText("无法分配任务 VFO"));return false;}
    }
    c.setActiveVfo(vfo);
    // Leave enough room for the expected Doppler excursion before starting IQ.
    if (!inBand && satellite) c.setCenterFrequency(hz);
    j["tuned"]=true;
    if (!c.applyActivePreset(hz,mode.toStdString(),width)) {finish(uiText("调谐失败"));return false;}
    j["actualMode"]=c.activeModeName();j["actualWidth"]=c.activeBandwidth();
    double analysisWidth=module && module->bandwidth>0 ? module->bandwidth : c.activeBandwidth();
    // A narrow audio mode must not filter out the sidebands before the
    // classifier can look for a weather image on a satellite downlink.
    if (satellite && key=="auto" && c.sampleRate()>=64000 &&
        std::abs(c.activeFrequency()-c.centerFrequency())+20000+margin<=c.sampleRate()*.5)
        analysisWidth=std::max(analysisWidth,40000.);
    j["analysisWidth"]=analysisWidth;
    j["centerHz"]=c.centerFrequency();
    if (std::abs(j["oldCenter"].toDouble()-c.centerFrequency())>.5) {
        // A remote LO request may be acknowledged only after queued IQ has
        // drained. Wait for a fresh block and an idle tuning state before
        // arming the decoder, timestamping the job or opening a recording.
        j["settlingSamples"]=qulonglong(c.engine_->stats().samplesRead);
        j["settlingStart"]=now();j["state"]="acquiring";
        checkpoint();emit jobsChanged();message(uiText("等待调谐后的新 IQ 数据"));
        return false;
    }
    return true;
}

bool GeoService::record(qint64 t) {
    auto& c=app_;
    auto& j=active_;
    if (!j.contains("tuned") && !prepare(t)) return false;
    const auto hz=j["hz"].toDouble();
    const int vfo=j["vfo"].toInt();
    const auto key=j["decoder"].toString();
    if (j.contains("settlingSamples")) {
        if (c.lastStats_.samplesRead<=j["settlingSamples"].toULongLong() || c.lastStats_.tuning.pending) return false;
        if (c.activeVfo()!=vfo || c.engine_->nativeChannel(vfo) || std::abs(c.activeFrequency()-hz)>.5 ||
            c.activeModeName()!=j["actualMode"] || std::abs(c.activeBandwidth()-j["actualWidth"].toDouble())>.5 ||
            std::abs(c.centerFrequency()-j["centerHz"].toDouble())>.5) {
            finish(uiText("调谐等待期间信道已改变"));return false;
        }
        j.remove("settlingSamples");j.remove("settlingStart");
    }
    if (!key.isEmpty() && key!="auto" && !mount(key)) {finish(uiText("解码器挂载失败"));return false;}
    if (j["kind"]=="sat") {
        if (!c.startPassTracking(j["tle"].toString(),j["lat"].toDouble(),j["lon"].toDouble(),hz,-1)) {
            finish(uiText("多普勒跟踪失败"));return false;
        }
        j["tracking"]=true;
    }
    const auto path=c.recordingFilePath("iq",c.centerFrequency());
    j["centerHz"]=c.centerFrequency();j["sampleRate"]=c.sampleRate();
    j["prerollSeconds"]=j["kind"]=="discovery" ? c.lastStats_.iqPrerollSeconds : 0.;
    j["temporary"]=vfo!=0;
    j["droppedBefore"]=qulonglong(c.lastStats_.samplesDropped);
    j["overflowsBefore"]=qulonglong(c.lastStats_.sourceOverflows);
    j["recordingMs"]=now();
    if (j["recordingMs"].toLongLong()>=j["end"].toLongLong()) {finish(uiText("设备准备完成时窗口已结束"));return false;}
    j["startDelayMs"]=j["recordingMs"].toLongLong()-j["start"].toLongLong();
    if (!c.engine_->startIqRecording(std::filesystem::path(path.toStdU16String()),j["kind"]=="discovery",vfo,&missionCursor_)) {
        finish(uiText("无法录制 IQ · ")+QString::fromStdString(c.engine_->lastError()));return false;
    }
    lastObservationCursor_=missionCursor_;
    j["iq"]=path;j["iqSession"]=qulonglong(c.engine_->iqSession());
    j["recordingStartedUtc"]=iso(j["recordingMs"].toLongLong());j["state"]="recording";
    c.recordingStatus_=path;c.refreshStats();emit c.recordingChanged();
    if (j["audio"].toBool()) {
        const auto audio=c.recordingFilePath("mission_audio",hz);
        if (c.engine_->startAudioRecording(std::filesystem::path(audio.toStdU16String()),vfoRoute(vfo),
                c.config_.recording.audio_channels,static_cast<WavEncoding>(c.config_.recording.audio_bits),false)) {
            j["audioFile"]=audio;j["audioSession"]=qulonglong(c.engine_->audioSession());
            c.refreshStats();emit c.recordingChanged();
        } else j["audioError"]=QString::fromStdString(c.engine_->lastError());
    }
    checkpoint();emit jobsChanged();message(uiText("任务接收中 · ")+path);return true;
}

void GeoService::tick() {
    auto& c=app_;
    auto& j=active_;
    const auto t=now();
    if (!automated()) {
        if (jobs_.isEmpty() || jobs_.first().toMap()["start"].toLongLong()>t) return;
        j=jobs_.takeFirst().toMap();j["state"]="waiting";saveJobs();
    }
    if (t>=j["end"].toLongLong()) {
        if (j.contains("iq") && c.running() && c.recordingIq() && c.engine_ &&
            generation_==c.engineGeneration_ && c.engine_->iqSession()==j["iqSession"].toULongLong()) {
            j["state"]="completed";finish(j["kind"]=="sat" ? uiText("过境结束") : uiText("接收窗口结束"));
        } else finish(j.contains("iq") ? uiText("录制已中断") : uiText("错过窗口 · ")+j.value("waiting",uiText("未收到有效数据")).toString());
        return;
    }
    if (!j.contains("started") && !acquire(t)) return;
    if (!c.running() || !c.engine_ || generation_!=c.engineGeneration_) {finish(uiText("接收已中断"));return;}
    if (!j.contains("iq")) {
        if (!j.contains("waiting") && t-j.value("settlingStart",j["started"]).toLongLong()>30000) {
            finish(uiText("等待数据超时"));return;
        }
        if (!c.receiveReady() || !c.lastStats_.samplesRead || c.lastStats_.tuning.pending) return;
        if (c.daily_ || c.recordingIq() || c.recordingAudio() || c.scanning_ || c.pass_ || c.txBusy_ || c.ptt_!=AppController::Ptt::Idle) {
            finish(uiText("接收器忙"));return;
        }
        if (!record(t)) return;
    }
    const bool sat=j["kind"]=="sat";
    if (c.activeVfo()!=j["vfo"].toInt() || !c.recordingIq() ||
        c.engine_->iqSession()!=j["iqSession"].toULongLong() || (sat && !c.pass_) ||
        (mounted_!=c.engine_->nativeChannel(c.activeVfo())) || c.scanning_ || c.txBusy_ ||
        (!sat && std::abs(c.activeFrequency()-j["hz"].toDouble())>.5) ||
        c.activeModeName()!=j["actualMode"] || std::abs(c.activeBandwidth()-j["actualWidth"].toDouble())>.5) {
        finish(uiText("录制、调谐或跟踪已中断"));return;
    }
    if (t-j["last"].toLongLong()<1500) return;
    j["last"]=t;
    j["peakDbfs"]=std::max(j.value("peakDbfs",-200.).toDouble(),c.signalDbfs());
    if (mounted_) {
        const auto reading=mounted_->reading();
        j["decode"]=radio::decodeEvidence(j["mounted"].toString(),reading.frames,reading.rejected,mounted_->failed());
    }
    emit jobsChanged();
    if (!sat) return;
    auto pos=c.observeSatellite(j["tle"].toString(),j["lat"].toDouble(),j["lon"].toDouble(),j["hz"].toDouble(),false);
    if (!pos.contains("lat")) return;
    if (j["rotor"].toBool() && pos["el"].toDouble()>0) {
        if (!c.rotator_->ready() || !c.rotator_->point(pos["az"].toDouble(),pos["el"].toDouble())) {
            if (j.contains("pointed")) c.rotator_->stopMotion();
            j["rotor"]=false;j["rotorError"]=uiText("转台未就绪或定位失败");
            message(uiText("转台跟踪中断，继续接收"));
        } else j["pointed"]=true;
    }
    j["minDopplerHz"]=std::min(j.value("minDopplerHz",1e10).toDouble(),pos["doppler"].toDouble());
    j["maxDopplerHz"]=std::max(j.value("maxDopplerHz",-1e10).toDouble(),pos["doppler"].toDouble());
    pos["time"]=t;pos["utc"]=iso(t);pos["id"]=j["name"];pos["uid"]="orbit";pos["kind"]="sat";
    pos["altKm"]=pos["alt"];pos["hz"]=c.activeFrequency();pos["dbfs"]=c.signalDbfs();pos["source"]="SGP4";
    pos["mission"]=j["id"];pos["recording"]=j["iq"];
    if (!archive_.append({pos})) j["telemetryError"]=archive_.error;
}
} // namespace sdrx
