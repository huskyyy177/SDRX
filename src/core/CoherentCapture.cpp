// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/CoherentCapture.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <numbers>

namespace sdrx {
void CoherentCapture::gap() {
    auto expected=State::Recording;
    state_.compare_exchange_strong(expected,State::Lost);
}
void CoherentCapture::feed(std::span<const cf32> primary,std::span<const cf32> reference,
                           double rate,double center,std::optional<std::int64_t> stamp) {
    if (state()!=State::Recording) return;
    if (primary.size()!=reference.size() || !(rate>0) || !std::isfinite(center)) {gap();return;}
    if (!filled_) {rate_=rate;center_=center;startNs_=stamp;}
    const auto elapsed=stamp && startNs_ && *stamp>=*startNs_ ?
        double(std::uint64_t(*stamp)-std::uint64_t(*startNs_)) : -1.;
    if (rate!=rate_ || center!=center_ || stamp.has_value()!=startNs_.has_value() ||
        (stamp && (elapsed<0 || std::abs(elapsed*rate/1e9-filled_)>std::max(.6,rate*2.e-9)))) {
        gap();return;
    }
    const auto n=std::min(length-filled_,primary.size());
    for (std::size_t i=0;i<n;++i) {
        iq_[2*(filled_+i)]=primary[i];
        iq_[2*(filled_+i)+1]=reference[i];
    }
    filled_+=n;
    if (filled_==length) {
        auto expected=State::Recording;
        state_.compare_exchange_strong(expected,State::Complete);
    }
}
Coherence CoherentCapture::estimate() const {
    return state()==State::Complete ? estimate(iq_) : Coherence{};
}
Coherence CoherentCapture::estimate(std::span<const cf32> pairs) {
    Coherence result;
    if (pairs.size()!=length*2) return result;
    constexpr int guard=64;
    constexpr int span=(int(length)-2*guard)/8;
    const auto cross=[&](int lag,int first,int count) {
        std::complex<double> ab{};
        double aa=0,bb=0;
        for (int i=first;i<first+count;++i) {
            const std::complex<double> a=pairs[i*2],b=pairs[(i+lag)*2+1];
            ab+=b*std::conj(a);
            aa+=std::norm(a);bb+=std::norm(b);
        }
        return aa>0 && bb>0 ? ab/std::sqrt(aa*bb) : std::complex<double>{};
    };
    double second=0;
    for (int k=-guard;k<=guard;++k) {
        const auto strength=std::abs(cross(k,guard,span));
        if (strength>result.correlation) {
            second=result.correlation;
            result.correlation=strength;result.delay=k;
        } else second=std::max(second,strength);
    }
    const auto average=cross(result.delay,guard,span*8);
    result.phaseDegrees=std::arg(average)*180/std::numbers::pi;
    const bool unique=result.correlation-second>.025;
    result.correlation=std::abs(average);
    result.minimum=1;
    for (int part=0;part<8;++part) {
        const auto c=cross(result.delay,guard+part*span,span);
        result.minimum=std::min(result.minimum,std::abs(c));
        const double delta=std::abs(std::arg(c*std::conj(average)))*180/std::numbers::pi;
        result.phaseSpread=std::max(result.phaseSpread,delta);
    }
    result.locked=unique && result.minimum>=.75 && result.phaseSpread<=15 && result.correlation>=.8;
    return result;
}
QString CoherentCapture::save(const QString& path,int primary,int reference,const Coherence& result) const {
    if (state()!=State::Complete || !path.endsWith(".sigmf-data",Qt::CaseInsensitive) || primary==reference)
        return QStringLiteral("Invalid coherent capture");
    QFile data(path),meta(path.left(path.size()-4)+"meta");
    if (!data.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return data.errorString();
    if (!meta.open(QIODevice::WriteOnly|QIODevice::NewOnly)) {data.remove();return meta.errorString();}
    auto fail=[&](const QString& reason) {meta.remove();data.remove();return reason;};
    const auto size=qint64(iq_.size()*sizeof(cf32));
    if (data.write(reinterpret_cast<const char*>(iq_.data()),size)!=size || !data.flush()) return fail(data.errorString());
    QJsonObject global{{"core:version","1.2.0"},{"core:datatype","cf32_le"},{"core:sample_rate",rate_},
        {"core:num_channels",2},{"core:recorder","SDRX"},{"core:extensions",QJsonArray{QJsonObject{
        {"name","sdrx"},{"version","1.0.0"},{"optional",true}}}}};
    QJsonObject capture{{"core:sample_start",0},{"core:frequency",center_},
        {"sdrx:rx_channels",QJsonArray{primary,reference}}};
    if (startNs_) capture["sdrx:device_time_ns"]=QString::number(*startNs_);
    QJsonObject alignment{{"reference_delay_samples",result.delay},{"phase_deg",result.phaseDegrees},
        {"correlation",result.correlation},{"minimum",result.minimum},{"phase_spread_deg",result.phaseSpread},{"locked",result.locked}};
    QJsonObject annotation{{"core:sample_start",0},{"core:sample_count",int(length)},{"sdrx:coherence",alignment}};
    auto bytes=QJsonDocument(QJsonObject{{"global",global},{"captures",QJsonArray{capture}},
        {"annotations",QJsonArray{annotation}}}).toJson();
    if (meta.write(bytes)!=bytes.size() || !meta.flush()) return fail(meta.errorString());
    return {};
}
} // namespace sdrx
