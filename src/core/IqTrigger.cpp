// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/IqTrigger.h"
#include "core/RecordingTimeline.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <numbers>
#include <stdexcept>

namespace sdrx {
IqTrigger::IqTrigger(double rate,TriggerOptions options):rate_(rate),options_(options) {
    if (!(rate>=1000 && rate<=12000000 && std::isfinite(options.threshold)) ||
        unsigned(options.track)>2 || unsigned(options.edge)>2 ||
        options.widthUs<0 || options.widthUs>500000 || options.holdMs<0 || options.holdMs>60000)
        throw std::invalid_argument("Invalid IQ trigger");
    threshold_=options.threshold;
    if (options.track==TriggerOptions::Track::AmplitudeDb) {
        if (threshold_<-180 || threshold_>20) throw std::invalid_argument("Invalid trigger amplitude");
        threshold_=std::pow(10.,threshold_*.1);
    } else if (std::abs(threshold_)>(options.track==TriggerOptions::Track::PhaseDegrees ? 180. : rate*.5))
        throw std::invalid_argument("Trigger outside range");
    pre_=std::llround(rate*.2);post_=std::llround(rate*.5);
    width_=std::max<std::size_t>(1,std::ceil(rate*options.widthUs/1e6));
    hold_=std::llround(rate*options.holdMs/1000.);
    if (width_>post_) throw std::invalid_argument("Pulse wider than capture");
    // At most three buffers of 8.4M complex samples, one for single-shot.
    for (int i=0;i<(options.single?1:3);++i) {
        auto c=std::make_shared<TriggerClip>();
        c->rate=rate;c->options=options;c->marker=pre_;c->iq.resize(pre_+post_);
        pool_.push_back(std::move(c));
    }
}
bool IqTrigger::acquire() {
    for (auto& c:pool_) if (c.use_count()==1) { current_=c.get();return true; }
    return false;
}
void IqTrigger::restart(const RfBlockState& rf) {
    written_=0; candidate_.reset(); triggered_=positive_=false;
    previous_={}; anchor_=rf;next_=*rf.sourceIndex;
}
void IqTrigger::push(std::span<const cf32> input,double rate,const RfBlockState& rf) {
    if (!armed_ || input.empty()) return;
    if (rate!=rate_ || !rf.sourceIndex) {++resets_;armed_=false;return;}
    if (!anchor_.sourceIndex || rf.gap || *rf.sourceIndex!=next_ ||
        rf.revision!=anchor_.revision || rf.centerHz!=anchor_.centerHz) {
        if (anchor_.sourceIndex) ++resets_;
        restart(rf);eligible_=next_;
    }
    const auto size=pre_+post_;
    for (const auto z:input) {
        const auto pos=next_++;
        if (!current_ && !acquire()) {++missed_;return;}
        current_->iq[written_%size]=z;
        ++written_;
        if (!triggered_) {
            double v=std::norm(z);
            if (options_.track==TriggerOptions::Track::PhaseDegrees)
                v=std::arg(z)*180./std::numbers::pi;
            else if (options_.track==TriggerOptions::Track::FrequencyHz)
                v=std::arg(z*std::conj(previous_))*rate_/(2*std::numbers::pi);
            const bool above=v>=threshold_;
            const bool side=options_.edge==TriggerOptions::Edge::Falling ? !above : above;
            const bool crosses=(options_.edge==TriggerOptions::Edge::Level || positive_!=above);
            if (!side) candidate_.reset();
            else if (!candidate_ && crosses && written_>pre_ && pos>=eligible_) candidate_=pos;
            if (candidate_ && pos-*candidate_+1>=width_) triggered_=true;
            previous_=z;positive_=above;
        }
        if (!triggered_ || next_-*candidate_<post_) continue;
        current_->first=advanceRf(anchor_,next_-size-*anchor_.sourceIndex,rate_);
        current_->absolute=*candidate_;
        current_->number=++count_;
        current_->start=written_%size;
        for (const auto& c:pool_) if (c.get()==current_) {latest_.store(c);break;}
        if (options_.single) {armed_=false;return;}
        eligible_=*candidate_+hold_;
        current_=nullptr;written_=0;candidate_.reset();triggered_=false;
    }
}

QString TriggerClip::save(const QString& path,const std::atomic_bool& cancel) const {
    if (!path.endsWith(".sigmf-data",Qt::CaseInsensitive) || iq.empty() || start>=iq.size() || marker>=iq.size())
        return QStringLiteral("Invalid SigMF dataset");
    QFile data(path),meta(path.left(path.size()-4)+"meta");
    if (!data.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return data.errorString();
    if (!meta.open(QIODevice::WriteOnly|QIODevice::NewOnly)) {data.remove();return meta.errorString();}
    auto fail=[&](const QString& reason) {meta.remove();data.remove();return reason;};
    for (std::size_t i=0;i<iq.size();) {
        if (cancel) return fail(QStringLiteral("Cancelled"));
        const auto offset=(start+i)%iq.size();
        const auto n=std::min<std::size_t>({32768,iq.size()-offset,iq.size()-i});
        const auto bytes=qint64(n*sizeof(cf32));
        if (data.write(reinterpret_cast<const char*>(iq.data()+offset),bytes)!=bytes) return fail(data.errorString());
        i+=n;
    }
    if (!data.flush()) return fail(data.errorString());
    const RecordingEvent event{0,0,first};
    auto annotations=QJsonDocument::fromJson(QByteArray::fromStdString(encodeTimeline(std::span(&event,1)))).array();
    QJsonObject trigger{{"absolute_sample",QString::number(absolute)},{"index_exact",first.indexExact},
        {"track",int(options.track)},{"edge",int(options.edge)},{"threshold",options.threshold},
        {"width_us",options.widthUs},{"hold_ms",options.holdMs}};
    annotations.append(QJsonObject{{"core:sample_start",qint64(marker)},{"core:sample_count",1},
        {"core:label","SDRX IQ trigger"},{"sdrx:trigger",trigger}});
    QJsonObject capture{{"core:sample_start",0},{"core:frequency",first.centerHz}};
    if (first.captureUtcNs) capture["core:datetime"]=QString::fromStdString(captureIsoUtc(*first.captureUtcNs));
    QJsonObject global{{"core:version","1.2.0"},{"core:datatype","cf32_le"},{"core:sample_rate",rate},
        {"core:recorder","SDRX"},{"core:extensions",QJsonArray{QJsonObject{{"name","sdrx"},{"version","1.0.0"},{"optional",true}}}}};
    const auto bytes=QJsonDocument(QJsonObject{{"global",global},{"captures",QJsonArray{capture}},{"annotations",annotations}}).toJson();
    if (cancel) return fail(QStringLiteral("Cancelled"));
    if (meta.write(bytes)!=bytes.size() || !meta.flush()) return fail(meta.errorString());
    return {};
}
} // namespace sdrx
