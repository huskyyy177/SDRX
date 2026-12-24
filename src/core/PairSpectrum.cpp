// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/PairSpectrum.h"
#include "dsp/DspUtil.h"
#include "dsp/Fft.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace sdrx {
namespace {
using Complex=std::complex<double>;
struct Record {
    double rate=0,center=0;
    int first=-1,second=-1;
    std::vector<cf32> iq;
};
Record readPair(const QString& meta) {
    static_assert(std::endian::native==std::endian::little);
    QFile file(meta);
    if (!meta.endsWith(".sigmf-meta",Qt::CaseInsensitive) ||
        !file.open(QIODevice::ReadOnly) || file.size()>1024*1024)
        throw std::runtime_error("Cannot open SigMF metadata");
    const auto root=QJsonDocument::fromJson(file.readAll()).object();
    const auto global=root["global"].toObject();
    const auto captures=root["captures"].toArray();
    if (captures.size()!=1 || global["core:datatype"].toString()!="cf32_le" ||
        global["core:num_channels"].toInt()!=2 || global.contains("core:dataset") ||
        global["core:offset"].toDouble()!=0 || global["core:trailing_bytes"].toDouble()!=0)
        throw std::runtime_error("Expected a single SDRX dual-RX CF32 segment");
    const auto capture=captures.at(0).toObject();
    const auto channels=capture["sdrx:rx_channels"].toArray();
    Record r;
    r.rate=global["core:sample_rate"].toDouble();
    r.center=capture["core:frequency"].toDouble();
    if (channels.size()!=2 || capture["core:sample_start"].toInt(-1)!=0 ||
        capture["core:header_bytes"].toDouble()!=0 || !(r.rate>0 && r.rate<=1.e8 && r.center>0 && r.center<=1.e10))
        throw std::runtime_error("Missing dual RX channel, rate or RF frequency");
    r.first=channels[0].toInt(-1);r.second=channels[1].toInt(-1);
    if (r.first<0 || r.second<0 || r.first==r.second)
        throw std::runtime_error("Expected two different RX channels");
    QFile data(meta.left(meta.size()-4)+"data");
    r.iq.resize(2*CoherentCapture::length);
    const auto bytes=qint64(r.iq.size()*sizeof(cf32));
    if (!data.open(QIODevice::ReadOnly) || data.size()!=bytes ||
        data.read(reinterpret_cast<char*>(r.iq.data()),bytes)!=bytes)
        throw std::runtime_error("Expected 65,536 dual-RX sample pairs");
    for (const auto v:r.iq)
        if (!(std::norm(Complex(v))<1.e12)) throw std::runtime_error("Invalid IQ samples");
    return r;
}
} // namespace

double PairBin::coherence() const {
    return primary>1.e-20 && reference>1.e-20 ? std::clamp(std::norm(cross)/(primary*reference),0.,1.) : 0.;
}
bool PairSpectrum::unaliased(double meters) const {
    return calibration.locked && center>rate/2 && meters>0 && 2*meters*(center+rate/2)<speed;
}
std::optional<double> PairSpectrum::direction(double meters) const {
    if (bins.size()!=size || !unaliased(meters) || bins[peak].coherence()<.9) return {};
    const auto scale=kTwoPi*frequency(peak)*meters/speed;
    // A very short baseline gives little angular sensitivity. A broadband
    // field or unresolved sources cannot yield a single bearing.
    if (scale<.2) return {};
    std::array<double,size> powers{};
    for (std::size_t i=0;i<size;++i) powers[i]=bins[i].primary;
    std::nth_element(powers.begin(),powers.begin()+size/2,powers.end());
    if (bins[peak].primary<=32*std::max(1.e-18,powers[size/2])) return {};
    const auto sine=-std::arg(bins[peak].cross)/scale;
    if (std::abs(sine)>1) return {};
    return std::asin(sine)*180/kPi;
}
std::pair<double,double> PairSpectrum::beam(unsigned index,double meters,double angleDegrees) const {
    if (index>=bins.size() || !unaliased(meters) || !(std::abs(angleDegrees)<=90))
        throw std::invalid_argument("Invalid calibration, baseline or steering angle");
    const auto lag=meters*std::sin(angleDegrees*kPi/180)/speed;
    const auto& b=bins[index];
    const auto cross=2.*(b.cross*std::polar(1.,kTwoPi*frequency(index)*lag)).real();
    const auto power=b.primary+b.reference;
    return {.25*std::max(0.,power+cross),.25*std::max(0.,power-cross)};
}

PairSpectrum PairSpectrum::load(const QString& captureMeta,const QString& splitterMeta) {
    const auto signal=readPair(captureMeta);
    PairSpectrum out;
    out.center=signal.center;out.rate=signal.rate;
    out.firstRx=signal.first;out.secondRx=signal.second;
    Complex correction{1,0};
    constexpr int guard=64;
    if (!splitterMeta.isEmpty()) {
        if (QFileInfo(splitterMeta)==QFileInfo(captureMeta))
            throw std::invalid_argument("Choose a separate splitter calibration");
        const auto ref=readPair(splitterMeta);
        if (signal.first!=ref.first || signal.second!=ref.second ||
            signal.rate!=ref.rate || signal.center!=ref.center)
            throw std::invalid_argument("Calibration and recording must use the same RX order, clock and center");
        // Recompute on the original samples, including uniqueness, correlation
        // and phase stability across all eight blocks. Ignore stored labels.
        out.calibration=CoherentCapture::estimate(ref.iq);
        if (!out.calibration.locked || std::abs(out.calibration.delay)>=guard)
            throw std::invalid_argument("Calibration needs a stable broadband splitter signal");
        Complex cross{};
        double power=0;
        for (int i=guard;i<int(CoherentCapture::length)-guard;++i) {
            const Complex a=ref.iq[2*i],b=ref.iq[2*(i+out.calibration.delay)+1];
            cross+=b*std::conj(a);
            power+=std::norm(a);
        }
        const auto gain=cross/power;
        if (!(std::abs(gain)>.01 && std::abs(gain)<100.)) throw std::invalid_argument("Unusable path gain");
        out.relativeGainDb=20*std::log10(std::abs(gain));
        correction=1./gain;
    }
    const auto window=makeWindow(size,WindowType::Hann);
    const auto sum=std::accumulate(window.begin(),window.end(),0.);
    Fft fft(size);
    std::vector<cf32> a(size),b(size);
    out.bins.resize(size);
    // Perform time alignment before windowing so samples at the edges
    // of each Hann window see the same weight on both channels.
    for (int start=guard;start+int(size)<=int(CoherentCapture::length)-guard;start+=int(size)/2) {
        for (int k=0;k<int(size);++k) {
            a[k]=signal.iq[2*(start+k)]*window[k];
            b[k]=cf32(Complex(signal.iq[2*(start+k+out.calibration.delay)+1])*correction)*window[k];
        }
        fft.forward(a.data());fft.forward(b.data());
        for (std::size_t i=0;i<size;++i) {
            auto& bin=out.bins[(i+size/2)%size];
            bin.primary+=std::norm(Complex(a[i]));
            bin.reference+=std::norm(Complex(b[i]));
            bin.cross+=Complex(b[i])*std::conj(Complex(a[i]));
        }
        ++out.windows;
    }
    const auto factor=1./(sum*sum*out.windows);
    for (unsigned k=0;k<size;++k) {
        auto& bin=out.bins[k];
        bin.primary*=factor;bin.reference*=factor;bin.cross*=factor;
        if (bin.primary>out.bins[out.peak].primary) out.peak=k;
    }
    if (out.bins[out.peak].primary<1e-18) throw std::runtime_error("No usable signal at RX A");
    return out;
}
} // namespace sdrx
