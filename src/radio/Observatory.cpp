#include "radio/Observatory.h"
#include <QDateTime>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
namespace {
constexpr double hydrogenRest=1420405751.77;
double db(double power) { return 10*std::log10(std::max(1e-18,power)); }
}
Observatory::Observatory(Observation mode,double rate,double center,double bandwidth,double seconds,const std::filesystem::path& path)
    : mode_(mode),rate_(rate),center_(center),bandwidth_(bandwidth),
      windowCount_(std::max<size_t>(1,size_t(std::ceil(seconds*rate/bins)))),file_(path) {
    for(size_t i=0;i<bins;++i) { hann_[i]=float(.5-.5*std::cos(kTwoPi*i/bins)); norm_+=hann_[i]*hann_[i]; }
    if(!file_.open(QIODevice::WriteOnly|QIODevice::NewOnly)) throw std::runtime_error(file_.errorString().toStdString());
    QByteArray header="processing_utc,sample_seconds,center_hz,input_rate_hz,bandwidth_hz,integration_s,channel_dbfs";
    if(mode_==Observation::Hydrogen) {
        header+=",peak_hz,topocentric_km_s,peak_over_band_edge_db";
        for(size_t i=0;i<bins;++i) header+=",bin_"+QByteArray::number(center_+(double(i)-bins/2)*rate_/bins,'f',2)+"_hz_dbfs";
    }
    header+='\n';
    if(file_.write(header)!=header.size()) throw std::runtime_error(file_.errorString().toStdString());
}
Measurement Observatory::publish() {
    Measurement m{};m.elapsed=samples_/rate_;m.powerDb=db(energy_/(bins*count_));
    const double scale=1./(bins*norm_*count_);
    QString summary=QStringLiteral("通带 %1 dBFS · 积分 %2 s").arg(m.powerDb,0,'f',2).arg(bins*count_/rate_,0,'f',2);
    QByteArray row=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toLatin1();
    auto add=[&](double value){ row+=',';row+=QByteArray::number(value,'f',5); };
    add(m.elapsed);add(center_);add(rate_);add(bandwidth_);add(bins*count_/rate_);add(m.powerDb);
    if (mode_==Observation::Hydrogen) {
        size_t peak=0; double maxPower=-1;
        std::vector<double> edges;
        for(size_t i=0;i<bins;++i){
            const double offset=(double(i)-bins/2)*rate_/bins, power=sum_[(i+bins/2)%bins];
            if(std::abs(offset)>bandwidth_*.45) continue;
            if(std::abs(offset)>bandwidth_*.30) edges.push_back(power);
            if(power>maxPower){maxPower=power;peak=i;}
        }
        if(!edges.empty() && maxPower>0){
            auto median=edges.begin()+edges.size()/2;std::nth_element(edges.begin(),median,edges.end());
            m.hasLine=true; m.peakHz=center_+(double(peak)-bins/2)*rate_/bins;
            m.velocity=299792.458*(1-m.peakHz/hydrogenRest); m.excessDb=db(maxPower*scale)-db(*median*scale);
            summary+=QStringLiteral(" · 谱峰 %1 MHz · 站心速度 %2 km/s · 峰/基线 %3 dB").arg(m.peakHz/1e6,0,'f',6).arg(m.velocity,0,'f',2).arg(m.excessDb,0,'f',1);
            add(m.peakHz);add(m.velocity);add(m.excessDb);
        } else row+=",,,";
        for(size_t i=0;i<bins;++i) add(db(sum_[(i+bins/2)%bins]*scale));
    }
    row+='\n';
    if(file_.write(row)!=row.size() || !file_.flush()) throw std::runtime_error(file_.errorString().toStdString());
    m.summary=summary.toStdString();
    count_=0; energy_=0; sum_.fill(0); return m;
}
std::optional<Measurement> Observatory::feed(std::span<const cf32> iq) {
    std::optional<Measurement> result;
    for(auto z:iq) {
        energy_+=std::norm(z); ++samples_;
        if(mode_==Observation::Hydrogen) block_[pending_]=z*hann_[pending_];
        if(++pending_!=bins) continue;
        pending_=0;
        if(mode_==Observation::Hydrogen) {
            fft_.forward(block_.data());
            for(size_t i=0;i<bins;++i) sum_[i]+=std::norm(block_[i]);
        }
        if(++count_==windowCount_) result=publish();
    }
    return result;
}
}
