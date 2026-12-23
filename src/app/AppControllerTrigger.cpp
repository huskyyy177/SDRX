// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/AppController.h"
#include "core/CoherentCapture.h"
#include <QtConcurrentRun>
#include <numbers>

namespace sdrx {
QVariantMap AppController::dualStatus() const {
    return {{"active",bool(dual_)},{"saving",dualSaving_},{"message",dualMessage_}};
}
bool AppController::captureDual(const QUrl& path) {
    if (!path.isLocalFile() || !path.toLocalFile().endsWith(".sigmf-data",Qt::CaseInsensitive) ||
        !engine_ || !receiveReady() || dual_ || dualSaving_ || config_.source.frontend.referenceChannel<0)
        return false;
    auto capture=std::make_shared<CoherentCapture>();
    dualRevision_=engine_->rfRevision();
    if (!engine_->setDualCapture(capture)) return false;
    dual_=std::move(capture);dualPath_=path.toLocalFile();dualTimer_.start();
    dualMessage_=uiText("正在同步采集两路原始 IQ");
    emit statsChanged();return true;
}
void AppController::cancelDual() {
    if (!dual_) return;
    if (engine_) engine_->setDualCapture({});
    dual_->gap();dual_.reset();
    dualMessage_=uiText("双路采集已取消");
    emit statsChanged();
}
void AppController::pollDual() {
    if (!engine_ || !dual_) return;
    const auto state=dual_->state();
    if (state==CoherentCapture::State::Lost || engine_->rfRevision()!=dualRevision_ ||
        (state!=CoherentCapture::State::Complete && (!engine_->running() || dualTimer_.elapsed()>5000))) {
        cancelDual();dualMessage_=uiText("采集超时、失锁或接收条件变化，未保存");return;
    }
    if (state!=CoherentCapture::State::Complete) return;
    engine_->setDualCapture({});
    auto capture=std::move(dual_);
    const auto primary=config_.source.frontend.channel;
    const auto reference=config_.source.frontend.referenceChannel;
    dualSaving_=true;
    auto watcher=new QFutureWatcher<QString>(this);
    connect(watcher,&QFutureWatcher<QString>::finished,this,[this,watcher] {
        dualSaving_=false;dualMessage_=watcher->result();watcher->deleteLater();emit statsChanged();
    });
    watcher->setFuture(QtConcurrent::run([capture,path=dualPath_,primary,reference]{
        const auto result=capture->estimate();
        const auto error=capture->save(path,int(primary),reference,result);
        if (!error.isEmpty()) return error;
        return uiText("%1 · 延迟 %2 样本 · 相位 %3° · 相关度 %4")
            .arg(result.locked ? uiText("已锁定") : uiText("失锁或时延不确定"))
            .arg(result.delay).arg(result.phaseDegrees,0,'f',2).arg(result.correlation,0,'f',4);
    }));
}
bool AppController::armTrigger(int track,int edge,double threshold,int widthUs,int holdMs,bool single) {
    if (!engine_ || !receiveReady() || scanning_ || triggerCancel_) return false;
    const TriggerOptions options{TriggerOptions::Track(track),TriggerOptions::Edge(edge),threshold,widthUs,holdMs,single};
    try {
        auto worker=std::make_shared<IqTrigger>(sampleRate(),options);
        engine_->setIqTrigger(worker);
        trigger_=std::move(worker);triggerClip_.reset();triggerResult_.clear();
        return true;
    } catch (const std::exception&) {
        emit errorOccurred(uiText("触发参数无效或采样率超过 12 MSa/s"));
        return false;
    }
}
void AppController::stopTrigger() {
    if (!trigger_) return;
    if (engine_) engine_->setIqTrigger({});
    triggerClip_=trigger_->clip();
    trigger_.reset();
}
QVariantMap AppController::triggerView(double cursor,int zoom) const {
    QVariantMap data{{"armed",trigger_ && trigger_->armed()},{"busy",bool(triggerCancel_)},{"result",triggerResult_},
        {"resets",trigger_ ? trigger_->resets():0},{"missed",trigger_ ? trigger_->missed():0}};
    const auto c=trigger_ ? trigger_->clip() : triggerClip_;
    if (!c || !std::isfinite(cursor)) return data;
    const auto n=c->iq.size();
    const auto span=std::max<std::size_t>(2,n/std::clamp(zoom,1,10000));
    const auto offset=std::min(c->marker-span/4,n-span);
    const auto index=offset+std::llround(std::clamp(cursor,0.,1.)*(span-1));
    const auto absSample=*c->first.sourceIndex+index;
    const auto db=[&](std::size_t i){return 10*std::log10(std::max(1e-18,double(std::norm(c->at(i)))));};
    const auto phase=[&](std::size_t i){return std::arg(c->at(i))*180./std::numbers::pi;};
    const auto frequency=[&](std::size_t i){return i ? std::arg(c->at(i)*std::conj(c->at(i-1)))*c->rate/(2*std::numbers::pi) : 0.;};
    data["sample"]=QString::number(absSample);
    data["exact"]=c->first.indexExact;
    data["marker"]=QString::number(c->absolute);
    data["timeMs"]=(double(index)-c->marker)*1e3/c->rate;
    data["spanMs"]=span*1000./c->rate;
    data["markerX"]=double(c->marker-offset)/(span-1);
    data["db"]=db(index);data["degrees"]=phase(index);
    if (index) data["hz"]=frequency(index);
    data["number"]=qulonglong(c->number);
    data["center"]=c->first.centerHz;
    QVariantList points;
    for (std::size_t j=0;j<512;++j) {
        auto i=offset+j*(span-1)/511;
        const auto jMarker=std::llround(511.*(c->marker-offset)/(span-1));
        if (j==std::size_t(jMarker)) i=c->marker;
        points.append(std::clamp((db(i)+100.)/100.,0.,1.));
        points.append(.5+phase(i)/360.);
        points.append(.5+frequency(i)/c->rate);
    }
    data["points"]=points;
    return data;
}
bool AppController::exportTrigger(const QUrl& destination) {
    auto c=trigger_ ? trigger_->clip() : triggerClip_;
    if (!c || triggerCancel_ || !destination.isLocalFile()) return false;
    const auto path=destination.toLocalFile();
    auto cancel=triggerCancel_=std::make_shared<std::atomic_bool>(false);
    triggerResult_.clear();
    auto watcher=new QFutureWatcher<QString>(this);
    connect(watcher,&QFutureWatcher<QString>::finished,this,[this,watcher,path] {
        const auto error=watcher->result();
        triggerResult_=error.isEmpty() ? path : *triggerCancel_ ? uiText("已取消导出") : error;
        triggerCancel_.reset();watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([c,path,cancel]{return c->save(path,*cancel);}));
    return true;
}
void AppController::cancelTriggerExport() {
    if (triggerCancel_) *triggerCancel_=true;
}
} // namespace sdrx
