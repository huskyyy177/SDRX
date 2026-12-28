// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/UiText.h"
#include "app/GeoService.h"
#include "app/AppController.h"
#include "app/SpectrumMonitor.h"
#include "radio/SignalAnalysis.h"
#include <QtConcurrentRun>
#include <QDateTime>
#include <algorithm>
#include <cmath>

namespace sdrx {
namespace {
QString contextFor(const BandPlan& custom,double hz) {
    QStringList context;
    for (const auto& entry:custom.matching(hz)) {
        context<<entry.name;
        if (!entry.type.isEmpty()) context<<entry.type;
        if (context.size()>=12) break;
    }
    for (const auto& ref:BandPlan::referenceLabels()) {
        const auto b=ref.toMap();
        if (hz>=b["start"].toDouble() && (hz<b["end"].toDouble() || hz==b["start"].toDouble()))
            context<<b["name"].toString();
    }
    context.removeDuplicates();
    return context.join(" / ").left(512);
}
QVariantMap surveyWindow(const IqHistory::Frozen& frozen,const QVariantMap& request,
                         const BandPlan& bands,const QStringList& available,
                         const std::vector<SurveyPeak>& events) {
    const auto capture=frozen.copy();
    const double rate=capture.rate,center=capture.center;
    auto identify=[&](double hz,double width) {
        radio::SignalRequest channel{hz,width,contextFor(bands,hz),available,request.value("trials",true).toBool()};
        channel.overlapSamples=request.value("overlapSamples").toUInt();
        if (request["type"]=="mission" && capture.first && capture.first->captureUtcNs)
            channel.windowUtcMs=qint64(*capture.first->captureUtcNs/1000000);
        auto result=radio::identifySignal(capture.iq,rate,center,channel);
        result["centerHz"]=center;
        result["inputRate"]=rate;
        if (capture.first) {
            const auto& first=*capture.first;
            if (first.captureUtcNs) result["windowUtcMs"]=qint64(*first.captureUtcNs/1000000);
            if (first.deviceTimeNs) result["deviceTimeNs"]=QString::number(*first.deviceTimeNs);
            if (first.sourceIndex) result["sourceIndex"]=QString::number(*first.sourceIndex);
            result["utcEstimated"]=first.estimatedUtc;
            result["indexExact"]=first.indexExact;
        }
        return result;
    };
    if (request.contains("hz")) return identify(request["hz"].toDouble(),request["width"].toDouble());
    const double threshold=request["minSnr"].toDouble();
    auto peaks=findSignals(capture.iq,rate,center,threshold,events);
    // Very short Mode S pulses may raise the entire FFT floor or fall
    // between integration windows. Use the local channel marker to test
    // those windows, and only introduce a new detection on frame evidence.
    QVariantMap pulsed;
    if (rate>=2000000 && available.contains("adsb")) {
        for (const auto& ref:BandPlan::referenceLabels()) {
            const auto b=ref.toMap();
            if (!b["marker"].toBool() || !b["name"].toString().contains("ADS-B")) continue;
            const auto hz=b["start"].toDouble();
            if (std::abs(hz-center)+800000>rate*.5 ||
                std::any_of(peaks.cbegin(),peaks.cend(),[&](const auto& p){return std::abs(p.hz-hz)<700000;})) continue;
            double sum=0,peak=0;
            for (auto x:capture.iq) {const double power=std::norm(x);sum+=power;peak=std::max(peak,power);}
            if (!(sum>0 && peak*capture.iq.size()>sum*std::pow(10.,threshold/10))) continue;
            const auto trial=identify(hz,1600000);
            if (trial.value("decision")!="validated" || trial.value("decoder")!="adsb") continue;
            pulsed=trial;
            peaks.insert(peaks.begin(),{hz,1600000,10*std::log10(peak),10*std::log10(peak*capture.iq.size()/sum),rate/16384,0});
            if (peaks.size()>32) peaks.resize(32);
            break;
        }
    }
    QVariantList rows;
    const int total=int(peaks.size());
    const auto offset=request["offset"].toInt();
    for (int i=0;i<total;++i) {
        const auto& p=peaks[i];
        auto hz=p.hz;
        double width=std::max(3000.,p.widthHz*1.45);
        // Use a nearby explicit channel marker to center a trial, never as
        // proof of that protocol. The observed peak stays in the report.
        for (const auto& ref:BandPlan::referenceLabels()) {
            const auto b=ref.toMap();
            if (!b["marker"].toBool()) continue;
            const auto name=b["name"].toString();
            const auto nominal=b["start"].toDouble();
            if (name.contains("AIS") && std::abs(hz-nominal)<11000) {hz=nominal;width=24000;}
            if (name.contains("ADS-B") && std::abs(hz-nominal)<700000) {hz=nominal;width=1600000;}
        }
        width=std::min({width,rate*.8,rate-2*std::abs(hz-center)-2});
        if (width<100) continue;
        auto existing=std::find_if(rows.begin(),rows.end(),[&](const QVariant& v){
            return std::abs(v.toMap()["hz"].toDouble()-hz)<1;
        });
        if (existing!=rows.end()) continue;
        QVariantMap row{{"hz",hz},{"peakHz",p.hz},{"width",width},{"detectedWidth",p.widthHz},
                        {"peakDb",p.peakDb},{"snr",p.snrDb},{"bin",p.binHz},{"cfarHits",p.windows},
                        {"band",contextFor(bands,hz)}};
        // Keep a bounded CPU budget even on crowded bands. Rotate through
        // weaker entries instead of classifying just the loudest forever.
        if (i==0 && !pulsed.isEmpty()) {
            row["analysis"]=pulsed;
            row["detection"]="pulses";
            row["snrMethod"]="peak-to-average";
        } else if ((i+total-offset%total)%total<4) row["analysis"]=identify(hz,width);
        rows<<row;
    }
    return {{"rows",rows},{"count",total}};
}
} // namespace

QVariantMap GeoService::survey() const {
    auto state=surveyOptions_;
    state["enabled"]=!surveyOptions_.isEmpty();
    state["busy"]=!inFlight_.isEmpty() || !manual_.isEmpty();
    state["cfar"]=app_.spectrumMonitor_->enabled();
    return state;
}

bool GeoService::startSurvey(double snr,int seconds,int cooldown,int limit,bool capture) {
    if (!(snr>=6 && snr<=80 && seconds>=2 && seconds<=3600 && cooldown>=0 && cooldown<=86400 &&
          limit>=1 && limit<=100 && app_.running() && app_.engine_ && (!capture || app_.sourceIndex()!=1))) {
        message(uiText("请先启动接收，检查发现门限、录制时长和次数。文件回放仅支持分析"));return false;
    }
    if (!surveyOptions_.isEmpty()) {message(uiText("请先停止当前发现任务"));return false;}
    surveyOptions_={{"minSnr",snr},{"seconds",seconds},{"cooldown",cooldown},{"remaining",limit},
                    {"capture",capture},{"rounds",0},{"limit",limit}};
    discoveries_.clear();cooldowns_.clear();surveyOffset_=0;nextSurvey_=0;
    auto* monitor=app_.spectrumMonitor_;
    if (!monitor->enabled() && monitor->start(24,6,5,3,500)) cfarSession_=monitor->session();
    app_.engine_->enableSurvey(true);
    surveyCursor_=app_.engine_->freezeHistory(0).cursor;
    surveyRf_=app_.engine_->rfRevision();
    message(capture ? uiText("正在发现信号 · 连续两次检出后安排 IQ 任务") : uiText("正在分析整个采样通带"));
    emit surveyChanged();
    return true;
}

void GeoService::resetSurveyHistory() {
    if (app_.engine_) app_.engine_->enableSurvey(!manual_.isEmpty() || !surveyOptions_.isEmpty() ||
        (active_.contains("iq") && (!active_.contains("analysis") || active_.contains("retryAnalysis"))));
}
void GeoService::stopSurvey() {
    if (!surveyOptions_.isEmpty()) {
        surveyOptions_.clear();
        if (cfarSession_==app_.spectrumMonitor_->session() && !cfarSession_.isEmpty()) app_.spectrumMonitor_->stop();
        cfarSession_.clear();
        if (inFlight_.value("type")=="survey") ++surveyGeneration_;
        message(uiText("宽带发现已停止"));
    }
    resetSurveyHistory();
    emit surveyChanged();
}
void GeoService::receiverClosing() {
    collect();
    if (automated() && active_.contains("started") && generation_==app_.engineGeneration_) {
        // The controller is already rebuilding. Do not stop the new engine
        // or restore a previous source's RF settings into this one.
        active_["closing"]=true;
        finish(uiText("信号源发生变化"));
    }
    ++surveyGeneration_;
    manual_.clear();
    stopSurvey();
    if (!discoveries_.isEmpty()) {discoveries_.clear();emit surveyChanged();}
    if (!analysis_.isEmpty()) {analysis_.clear();emit analysisChanged();}
}

bool GeoService::analyze(double hz,double width) {
    if (!app_.engine_ || !app_.receiveReady() || !validReceiveFrequency(hz) ||
        !(width>=100 && std::abs(hz-app_.centerFrequency())+.5*width<=.5*app_.sampleRate())) {
        message(uiText("请启动接收并选择采样通带内的有效频率与带宽"));return false;
    }
    manual_={{"type","manual"},{"hz",hz},{"width",width},{"requested",QDateTime::currentMSecsSinceEpoch()}};
    analysis_.clear();emit analysisChanged();
    app_.engine_->enableSurvey(true);
    message(uiText("正在收集连续 IQ 样本"));
    emit surveyChanged();
    return true;
}

void GeoService::surveyTick() {
    auto& c=app_;
    if (!c.running() || !c.engine_) {
        if (!surveyOptions_.isEmpty() || !manual_.isEmpty()) {manual_.clear();stopSurvey();}
        return;
    }
    const auto now=QDateTime::currentMSecsSinceEpoch();
    // A manual request has a short timeout even if a scheduled acquisition
    // is waiting on an input outage. The mission stays armed until its end.
    if (!manual_.isEmpty() && now-manual_.value("requested").toLongLong()>6000) {
        manual_.clear();analysis_={{"error","insufficient-samples"}};
        message(uiText("未能取得足够的连续 IQ"));emit analysisChanged();emit surveyChanged();
        resetSurveyHistory();
    }
    if (!inFlight_.isEmpty() || !c.receiveReady()) return;
    QVariantMap request;
    const bool retry=active_.contains("retryAnalysis") && now>=active_.value("retryAnalysis").toLongLong();
    if (active_.contains("iq") && (!active_.contains("analysis") || (retry && manual_.isEmpty()))) {
        request={{"type","mission"},{"id",active_["id"]},{"hz",c.activeFrequency()},
                 {"trials",active_.value("decoder")=="auto"},
                 {"width",active_.value("analysisWidth",c.activeBandwidth())},{"requested",active_["recordingMs"]}};
    } else if (!manual_.isEmpty()) request=manual_;
    else if (!surveyOptions_.isEmpty() && now>=nextSurvey_) {
        request={{"type","survey"},{"minSnr",surveyOptions_["minSnr"]},{"offset",surveyOffset_}};
    } else return;
    const bool survey=request["type"]=="survey";
    const auto wanted=std::min(2097152.,std::max(32768.,.65*c.sampleRate()));
    const auto elapsed=now-request["requested"].toLongLong();
    // Separate discovery rounds by samples, not elapsed wall time. A stalled
    // receiver cannot confirm the same burst twice. A mission can overlap
    // retries, but may never claim a packet from before its recording.
    const auto limit=std::size_t(std::min(2097152.,std::max(wanted,1.5*c.sampleRate())));
    const bool mission=request["type"]=="mission";
    if (mission && elapsed<650 && elapsed*c.sampleRate()*.001<wanted) return;
    auto frozen=c.engine_->freezeHistory(limit,survey ? surveyCursor_ : mission ? missionCursor_ : 0);
    // A retry may overlap an earlier window to catch a split packet, but
    // wall time alone cannot create new evidence or consume the retry budget.
    if (mission && frozen.cursor<=lastObservationCursor_) return;
    if (mission) {
        const auto fresh=std::min<std::uint64_t>(frozen.count,frozen.cursor-lastObservationCursor_);
        request["overlapSamples"]=qulonglong(frozen.count-fresh);
    }
    if (frozen.count<4096 || (frozen.count<wanted &&
        (survey ? frozen.count<std::min(16384.,.5*c.sampleRate()) : elapsed<1200))) return;
    if (request["type"]=="manual") manual_.clear();
    if (survey) nextSurvey_=now+1500;
    std::vector<SurveyPeak> events;
    if (survey && c.spectrumMonitor_->enabled()) {
        for (const auto& item:c.spectrumMonitor_->activeEvents()) {
            const auto e=item.toMap();
            if (e["rate"].toDouble()!=frozen.rate || e["center"].toDouble()!=frozen.center) continue;
            events.push_back({e["frequency"].toDouble(),e["width"].toDouble(),e["peak"].toDouble(),
                e["snr"].toDouble(),e["bin"].toDouble(),e["hits"].toUInt()});
        }
    }
    QStringList available;
    for (const auto& m:c.rxModules()) available<<m.toMap()["key"].toString();
    inFlight_=request;
    inFlight_["engine"]=qulonglong(c.engineGeneration_);
    inFlight_["cursor"]=qulonglong(frozen.cursor);
    inFlight_["rf"]=qulonglong(frozen.first ? frozen.first->revision : c.engine_->rfRevision());
    inFlight_["generation"]=surveyGeneration_;
    surveyWorker_.setFuture(QtConcurrent::run([frozen=std::move(frozen),request,bands=c.bandPlan_,available,events] {
        try {return surveyWindow(frozen,request,bands,available,events);}
        catch (const std::exception& e) {return QVariantMap{{"error",QString::fromUtf8(e.what())}};}
    }));
    emit surveyChanged();
}

void GeoService::surveyFinished() {
    auto& c=app_;
    const auto job=std::exchange(inFlight_,{});
    auto result=surveyWorker_.result();
    const bool current=c.engine_ && c.running() && job["engine"].toULongLong()==c.engineGeneration_ &&
                       job["generation"].toULongLong()==surveyGeneration_ &&
                       job["rf"].toULongLong()==c.engine_->rfRevision();
    if (current && job["type"]=="survey" && !surveyOptions_.isEmpty()) {
        if (result.contains("error")) message(result["error"].toString());
        else {
            if (surveyRf_!=job["rf"].toULongLong()) discoveries_.clear();
            surveyRf_=job["rf"].toULongLong();
            surveyCursor_=job["cursor"].toULongLong();
            surveyOffset_=(surveyOffset_+4)%std::max(1,result["count"].toInt());
            updateDiscovery(result["rows"].toList());
        }
    } else if (current && job["type"]=="mission" && automated() && active_["id"]==job["id"]) {
        lastObservationCursor_=job["cursor"].toULongLong();
        active_.remove("retryAnalysis");
        archiveSnapshot(result.take("trialEvents").toList());
        const auto omitted=result.value("decode").toMap().value("omittedEvents").toULongLong();
        if (omitted) active_["missedPackets"]=active_.value("missedPackets").toULongLong()+omitted;
        const auto now=QDateTime::currentMSecsSinceEpoch();
        auto observations=active_.value("observationsLog").toList();
        QVariantMap evidence{{"time",now}};
        for (auto k:{"modulation","classificationScore","decoder","decision","error","windowUtcMs","utcEstimated",
                    "sourceIndex","indexExact","inputSamples","overlapSamples","symbolRate","attempts"})
            if (result.contains(k)) evidence[k]=result[k];
        observations<<evidence;
        active_["observationsLog"]=observations;
        const auto previous=active_.value("analysis").toMap();
        if (previous.isEmpty() || previous.contains("error") || !result["decoder"].toString().isEmpty() ||
            result["classificationScore"].toDouble()>=previous["classificationScore"].toDouble())
            active_["analysis"]=result;
        if (active_["decoder"]=="auto" && !mounted_ && !result["decoder"].toString().isEmpty()) {
            if (!mount(result["decoder"].toString())) active_["decoderError"]=uiText("自动选择的解码器未能挂载");
        }
        // Revisit bursty channels at increasing intervals. Never replace a
        // mounted decoder or switch on a close scoring tie.
        if (active_["decoder"]=="auto" && !mounted_ && !active_.contains("decoderError") && observations.size()<8) {
            const auto wait=std::min(30000,1500<<int(observations.size()-1));
            if (now+wait+400<active_["end"].toLongLong()) active_["retryAnalysis"]=now+wait;
        }
        checkpoint();
        emit jobsChanged();
    } else if (job["type"]=="manual" && manual_.isEmpty()) {
        analysis_=current ? result : QVariantMap{{"error","source-changed"}};
        message(analysis_.contains("error") ? uiText("分析中止 · ")+analysis_["error"].toString() : uiText("分析完成 · ")+analysis_["modulation"].toString());
        emit analysisChanged();
    }
    resetSurveyHistory();
    emit surveyChanged();
}

void GeoService::updateDiscovery(const QVariantList& rows) {
    const auto now=QDateTime::currentMSecsSinceEpoch();
    auto& options=surveyOptions_;
    options["rounds"]=options["rounds"].toInt()+1;
    const auto cooldown=options["cooldown"].toLongLong()*1000;
    cooldowns_.removeIf([&](const auto& entry){return now-entry.second>=cooldown;});
    QVariantList updated;
    for (const auto& item:rows) {
        auto row=item.toMap();
        const auto hz=row["hz"].toDouble();
        const auto tolerance=std::max(3*row["bin"].toDouble(),std::min(2500.,.2*row["width"].toDouble()));
        row["observations"]=1;
        row["time"]=now;
        for (const auto& old:discoveries_) {
            const auto prior=old.toMap();
            if (std::abs(prior["hz"].toDouble()-hz)>tolerance || now-prior["time"].toLongLong()>12000) continue;
            row["observations"]=prior["observations"].toInt()+1;
            if (!row.contains("analysis") && prior.contains("analysis")) row["analysis"]=prior["analysis"];
            break;
        }
        row["cooling"]=std::any_of(cooldowns_.begin(),cooldowns_.end(),[&](const auto& entry){
            return std::abs(entry.first-hz)<std::max(3000.,tolerance);
        });
        updated<<row;
    }
    discoveries_=updated;
    if (!options["capture"].toBool() || automated() || app_.scanning() || app_.recordingIq() ||
        app_.recordingAudio() || options["remaining"].toInt()<=0) return;
    const auto seconds=options["seconds"].toInt();
    if (reserved(now,now+seconds*1000LL)) return;
    for (const auto& item:discoveries_) {
        auto row=item.toMap();
        if (row["observations"].toInt()<2 || row["cooling"].toBool() || !row.contains("analysis")) continue;
        auto analysis=row["analysis"].toMap();
        if (analysis.contains("error")) continue;
        const double hz=row["hz"].toDouble();
        const auto mod=analysis["modulation"].toString();
        auto mode=mod=="FM" ? (row["width"].toDouble()>70000 ? "WFM" : "NFM") :
                  mod=="AM" || mod=="CW" ? mod : QString("RAW");
        row["kind"]="discovery";row["id"]=mod+" · "+app_.formatFrequency(hz);
        if (plan(row,now,seconds,mode,"auto",false,row["width"].toDouble())) {
            cooldowns_.append({hz,now});
            options["remaining"]=options["remaining"].toInt()-1;
            if (options["remaining"].toInt()==0) options["capture"]=false;
        }
        break;
    }
}
} // namespace sdrx
