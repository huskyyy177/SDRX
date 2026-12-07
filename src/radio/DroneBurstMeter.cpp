#include "radio/DroneBurstMeter.h"
#include <algorithm>
#include <cmath>
#include <bit>
#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QtEndian>

namespace sdrx::radio {
DroneBurstMeter::DroneBurstMeter(double rate) : resampleI_(rate,15360000), resampleQ_(rate,15360000) {
    // Store the two conjugated matched-filter spectra. Normalizing the time
    // templates to unit energy makes the score independent of receiver gain.

    constexpr int roots[]={600,147};
    for (int k=0;k<2;++k) {
        std::array<cf32,symbol> training{};
        for (int carrier=-300;carrier<=300;++carrier) {
            if (carrier==0) continue;
            const double index=carrier+300;
            const double phase=kPi*roots[k]*index*(index+1)/601.;
            const auto conjugate=std::polar(1.f,float(std::remainder(phase,kTwoPi)));
            training[(carrier+symbol)%symbol]=conjugate;
            channelReference_[k][carrier+300]=std::conj(conjugate);
        }
        symbolFft_.forward(training.data());
        const float gain=1.f/std::sqrt(600.f*symbol);
        auto& filter=filters_[k];
        for (int n=0;n<symbol;++n) filter[n]=std::conj(training[n])*gain;
        fft_.forward(filter.data());
        for (auto& bin:filter) bin=std::conj(bin);
    }
    firstHistory_.resize(separation+7,0);
}
unsigned DroneBurstMeter::measure(std::span<const cf32> block) {
    std::copy(block.begin(),block.end(),spectrum_.begin());
    fft_.forward(spectrum_.data());
    std::array<double,symbol> power{};
    double energy=0;
    for(int n=0;n<symbol;++n) energy+=std::norm(block[n]);
    for(int n=0;n<symbol;++n) {
        power[n]=std::max(energy,1e-15);
        energy+=double(std::norm(block[n+symbol]))-std::norm(block[n]);
    }
    unsigned count=0;
    for(int k=0;k<2;++k) {
        for(int n=0;n<window;++n) correlation_[n]=std::conj(spectrum_[n]*filters_[k][n]);
        fft_.forward(correlation_.data());
        for(int n=0;n<symbol;++n) {
            const float score=float(std::norm(correlation_[n])/(power[n]*window*window));
            if (k==0) { firstScores_[n]=score; continue; }
            firstHistory_.push_back(firstScores_[n]);firstHistory_.pop_front();
            if (sample_>=nextBurst_ && score>.19f) {
                const auto begin=firstHistory_.begin()+3;
                const float paired=std::min(score,*std::max_element(begin,begin+7));
                if (paired>.19f) { detected_.push_back(sample_); ++count; confidence_=std::min(1.f,paired); nextBurst_=sample_+4*symbol; }
            }
            ++sample_;
        }
    }
    return count;
}
unsigned DroneBurstMeter::feed(std::span<const cf32> iq, const Report& report) {
    if (resampleI_.bypass()) pending_.insert(pending_.end(),iq.begin(),iq.end());
    else {
        inI_.resize(iq.size());inQ_.resize(iq.size());
        for(size_t i=0;i<iq.size();++i){ inI_[i]=iq[i].real(); inQ_[i]=iq[i].imag(); }
        resampleI_.process(inI_.data(),inI_.size(),outI_);resampleQ_.process(inQ_.data(),inQ_.size(),outQ_);
        for(size_t i=0;i<outI_.size();++i) pending_.emplace_back(outI_[i],outQ_[i]);
    }
    unsigned count=0;
    while(sample_+window<=base_+pending_.size())
        count+=measure(std::span(pending_).subspan(sample_-base_,window));
    constexpr size_t history=2*separation+80;
    const size_t end=base_+pending_.size();
    while (!detected_.empty()) {
        const auto second=detected_.front();
        if (second+3*1096+8+symbol>end) break;
        if (report && second>=base_+history) {
            auto fix=decodeAirframe(pending_.data()+second-base_-separation);
            if (fix) report(std::move(*fix));
        }
        detected_.pop_front();
    }
    const auto earliest=detected_.empty() ? sample_ : detected_.front();
    if (earliest>base_+history) {
        const auto next=earliest-history;
        pending_.erase(pending_.begin(),pending_.begin()+(next-base_));base_=next;
    }
    return count;
}
namespace {
// Systematic LTE rate-matching positions for the 91-byte identification record.
// Read the interleaver in column order (5-bit reversal), skipping its leading filler.
const auto& systematicBits() {
    static const auto positions=[] {
        std::array<int,1412> result{};
        int input=0;
        for(int col=0;col<32;++col) {
            unsigned reversed=0;
            for(int b=0;b<5;++b) reversed=(reversed<<1)|((col>>b)&1);
            for(unsigned index=reversed;index<1440;index+=32) if (index>=28)
                result[index-28]=(4148+input++)%7200;
        }
        return result;
    }();return positions;
}
const auto& whitening() {
    static const auto sequence=[] {
        std::array<bool,7200> result{};unsigned a=1,b=0x12345678;
        for(int i=-1600;i<7200;++i) {
            if(i>=0) result[i]=(a^b)&1;
            a=(a>>1)|(((a^(a>>3))&1)<<30);
            b=(b>>1)|(((b^(b>>1)^(b>>2)^(b>>3))&1)<<30);
        }
        return result;
    }();return sequence;
}
}
std::optional<Message> DroneBurstMeter::decodeAirframe(const cf32* pilot) {
    constexpr int stride=1096;
    cf32 prefix{};
    for(int row=-2;row<=4;++row) for(int n=-60;n<-8;++n) {
        const auto* sample=pilot+row*stride+n;
        prefix+=std::conj(*sample)*sample[symbol];
    }
    const float drift=std::arg(prefix)/symbol;
    auto transform=[&](int row) {
        const int offset=row*stride+(row==5 ? 8 : 0);
        std::array<cf32,symbol> spectrum;
        cf32 phasor=std::polar(1.f,-drift*offset);
        const cf32 step=std::polar(1.f,-drift);
        for(int n=0;n<symbol;++n){spectrum[n]=pilot[offset+n]*phasor;phasor*=step;}
        symbolFft_.forward(spectrum.data());return spectrum;
    };
    const auto first=transform(0), second=transform(2);
    std::array<cf32,601> channel{};cf32 difference{};
    for(int c=0;c<601;++c) {
        if(c==300) continue;
        const int bin=(c-300+symbol)%symbol;
        channel[c]=first[bin]*std::conj(channelReference_[0][c]);
        difference+=second[bin]*std::conj(channelReference_[1][c]*channel[c]);
    }
    const double rotation=std::arg(difference)/2.;
    std::array<cf32,3600> data;int count=0;
    for(int row:{-2,-1,1,3,4,5}) {
        const auto spectrum=transform(row);
        const cf32 phase=std::polar(1.f,float(-row*rotation));
        for(int c=0;c<601;++c) if(c!=300)
            data[count++]=spectrum[(c-300+symbol)%symbol]*std::conj(channel[c])*phase;
    }
    for(cf32 quadrant:{cf32(1,0),cf32(0,1),cf32(-1,0),cf32(0,-1)}) {
        auto octet=[&](int index) {
            unsigned out=0;
            for(int b=0;b<8;++b) {
                const int at=systematicBits()[index*8+b];
                const auto z=data[at/2]*quadrant;
                const bool bit=(at&1) ? z.real()>=0 : z.imag()<0;
                out=(out<<1)|(bit!=whitening()[at]);
            }
            return std::uint8_t(out);
        };
        if(octet(0)!=88 || octet(1)!=16) continue;
        std::uint16_t check=0x3692;
        for(int i=0;i<89;++i) {
            check^=octet(i);
            for(int bit=0;bit<8;++bit) check=(check>>1)^((check&1)?0x8408:0);
        }
        if (check!=(octet(89)|(unsigned(octet(90))<<8))) continue;
        auto coordinate=[&](int firstByte) {
            std::array<std::uint8_t,4> bytes;
            for(int i=0;i<4;++i) bytes[i]=octet(firstByte+i);
            return qFromLittleEndian<qint32>(bytes.data())/174533.;
        };
        Message result;result.text="DroneID · CRC 正确";
        const double lon=coordinate(23),lat=coordinate(27);
        if ((lat!=0 || lon!=0) && std::abs(lat)<=90 && std::abs(lon)<=180) {
            // Only the aircraft is a map target. A per-process identifier can
            // join its subsequent fixes without displaying a hardware serial.
            static const QByteArray salt=QByteArray::number(QRandomGenerator::system()->generate64(),16);
            QByteArray id=salt;for(int i=0;i<16;++i)id+=char(octet(7+i));
            result.station="UAV-"+QCryptographicHash::hash(id,QCryptographicHash::Sha256).toHex().left(10).toStdString();
            result.latitude=lat;result.longitude=lon;
            result.text+=" · 机体定位";
        } else result.text+=" · 尚无机体定位";
        return result;
    }
    return {};
}
}
