#include "radio/Narrowband.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sdrx::radio {
namespace {
// G3PLX PSK31 Varicode, indexed by 7-bit ASCII, most significant bit first.
constexpr std::array<unsigned,128> alphabet{
    0x02AB,0x02DB,0x02ED,0x0377,0x02EB,0x035F,0x02EF,0x02FD,
    0x02FF,0x00EF,0x001D,0x036F,0x02DD,0x001F,0x0375,0x03AB,
    0x02F7,0x02F5,0x03AD,0x03AF,0x035B,0x036B,0x036D,0x0357,
    0x037B,0x037D,0x03B7,0x0355,0x035D,0x03BB,0x02FB,0x037F,
    0x0001,0x01FF,0x015F,0x01F5,0x01DB,0x02D5,0x02BB,0x017F,
    0x00FB,0x00F7,0x016F,0x01DF,0x0075,0x0035,0x0057,0x01AF,
    0x00B7,0x00BD,0x00ED,0x00FF,0x0177,0x015B,0x016B,0x01AD,
    0x01AB,0x01B7,0x00F5,0x01BD,0x01ED,0x0055,0x01D7,0x02AF,
    0x02BD,0x007D,0x00EB,0x00AD,0x00B5,0x0077,0x00DB,0x00FD,
    0x0155,0x007F,0x01FD,0x017D,0x00D7,0x00BB,0x00DD,0x00AB,
    0x00D5,0x01DD,0x00AF,0x006F,0x006D,0x0157,0x01B5,0x015D,
    0x0175,0x017B,0x02AD,0x01F7,0x01EF,0x01FB,0x02BF,0x016D,
    0x02DF,0x000B,0x005F,0x002F,0x002D,0x0003,0x003D,0x005B,
    0x002B,0x000D,0x01EB,0x00BF,0x001B,0x003B,0x000F,0x0007,
    0x003F,0x01BF,0x0015,0x0017,0x0005,0x0037,0x007B,0x006B,
    0x00DF,0x005D,0x01D5,0x02B7,0x01BB,0x02B5,0x02D7,0x03B5
};
}
Psk31Receiver::Psk31Receiver(double rate) : sampleStep_(31.25*16/rate) {}
void Psk31Receiver::bit(bool value,const Report& report) {
    if (!value) {
        if (++zeros_==2) {
            auto it=std::find(alphabet.begin(),alphabet.end(),word_);
            if (length_ && length_<=10 && it!=alphabet.end()) {
                char c=char(it-alphabet.begin());
                if (c=='\r' || c=='\n') report(Message{"\n"});
                else if (c>=32 && c<127) report(Message{std::string(1,c)});
            }
            length_=word_=0;
        }
        zeros_=std::min(zeros_,2U);
    } else {
        if (zeros_==1 && length_) {word_<<=1; ++length_;}
        zeros_=0; word_=(word_<<1 | 1)&1023; length_=std::min(12U,length_+1);
    }
}
void Psk31Receiver::feed(std::span<const cf32> iq,const Report& report) {
    for (auto z:iq) {
        sum_+=std::complex<double>(z)*sampleStep_;
        samplePhase_+=sampleStep_;
        if (samplePhase_<1) continue;
        samplePhase_-=1;
        auto point=sum_; sum_={};
        // A raised-cosine phase reversal has its minimum amplitude halfway
        // between decisions. Lock the sampling phase to its 16-bin eye.
        magnitudes_[bucket_]+=.08*(std::abs(point)-magnitudes_[bucket_]);
        ++sinceDecision_;
        if (bucket_==best_ && sinceDecision_>=10) {
            if (std::norm(point)>1e-12 && std::norm(previous_)>1e-12) {
                const auto diff=point*std::conj(previous_);
                const double phase=std::arg(diff);
                // Squaring removes differential BPSK data for fine carrier tracking.
                frequency_+=.18*std::remainder(phase-frequency_,kPi);
                bit(std::cos(phase-frequency_)>=0, report);
            } else {word_=length_=0; zeros_=2;}
            previous_=point; sinceDecision_=0;
        }
        bucket_=(bucket_+1)%16;
        if (!bucket_) {
            auto edge=std::min_element(magnitudes_.begin(),magnitudes_.end());
            auto peak=std::max_element(magnitudes_.begin(),magnitudes_.end());
            if (*edge < .88 * (*peak)) best_=(int(edge-magnitudes_.begin())+8)%16;
        }
    }
}
IlsReceiver::IlsReceiver(double rate) : rate_(rate),rotation_{{std::polar(1.,-kTwoPi*90/rate),std::polar(1.,-kTwoPi*150/rate)}} {}
void IlsReceiver::feed(std::span<const cf32> iq,const Report& report) {
    for (auto z:iq) {
        const double am=std::abs(z); carrier_+=am;
        for (int i=0;i<2;++i) {tone_[i]+=am*oscillator_[i];oscillator_[i]*=rotation_[i];}
        if (++count_<std::lround(rate_)) continue;
        if (carrier_>1e-5*count_) {
            const double m90=2*std::abs(tone_[0])/carrier_, m150=2*std::abs(tone_[1])/carrier_;
            if (m90+m150>.05 && m90+m150<1.2) {
                char value[128];
                std::snprintf(value,sizeof(value),"ILS  90 Hz %.1f%%  ·  150 Hz %.1f%%  ·  DDM (90−150) %+.3f  ·  SDM %.3f",100*m90,100*m150,m90-m150,m90+m150);
                report(Message{value});
            }
        }
        carrier_=0;count_=0;tone_={};
        for (auto& osc:oscillator_) osc/=std::abs(osc);
    }
}
WeatherFax::WeatherFax(double rate) : rate_(rate),pixelStep_(2.*width/rate), pixels_(width) {}
void WeatherFax::feed(std::span<const cf32> iq,const std::function<void(Bytes)>& row) {
    for (auto z:iq) {
        sum_+=std::arg(z*std::conj(previous_))*rate_/kTwoPi;
        previous_=z; ++count_; phase_+=pixelStep_;
        if (phase_<1) continue;
        phase_-=1;
        pixels_[column_++]=uint8_t(std::clamp(std::lround((sum_/count_+400)*255/800),0L,255L));
        sum_=0; count_=0;
        if (column_!=width) continue;
        column_=0;
        // Phasing lines are mostly black with a white bar (~5% of a line).
        // A cyclic window handles reception starting in the middle of that bar.
        int whites=int(std::count_if(pixels_.begin(),pixels_.end(),[](auto p){return p>192;}));
        if (whites>width*.035 && whites<width*.065) {
            int run=0;
            for (int i=0; i<width+whites; ++i) {
                run=pixels_[i%width]>192 ? run+1 : 0;
                if (run>=whites-2) {whiteStart_=(i-run+1+width)%width;break;}
            }
        }
        Bytes leveled=pixels_;
        if (whiteStart_>=0) std::rotate(leveled.begin(),leveled.begin()+whiteStart_,leveled.end());
        row(std::move(leveled));
    }
}
}
