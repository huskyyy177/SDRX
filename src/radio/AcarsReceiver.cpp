#include "radio/AcarsReceiver.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace sdrx::radio {
namespace {
unsigned residual(std::span<const uint8_t> bytes) {
    unsigned crc=0;
    for (auto b:bytes) {
        crc^=b;
        for (int j=0;j<8;++j) crc=(crc>>1) ^ ((crc&1) ? 0x8408 : 0);
    }
    return crc;
}
}
std::optional<Message> AcarsReceiver::Slicer::bit(bool one) {
    // Octets arrive least-significant bit first. Match SYN SYN SOH at any bit
    // phase, including a receiver whose Costas loop has locked 180 degrees out.
    history=((history>>1)|(unsigned(one)<<23))&0xffffff;
    if (!collecting) {
        constexpr unsigned sync=0x011616;
        if (history==sync || history==(sync^0xffffff)) {
            invert=history!=sync; collecting=true; bytes.clear(); bitCount=0; crcBytes=-1;
        }
        return {};
    }
    if (++bitCount!=8) return {};
    bitCount=0;
    uint8_t byte=uint8_t(history>>16) ^ (invert ? 0xff : 0);
    bytes.push_back(byte);
    if (crcBytes<0) {
        if (!(std::popcount(byte)&1) || bytes.size()>246) { collecting=false; return {}; }
        if (byte==0x83 || byte==0x97) crcBytes=2;
        return {};
    }
    if (--crcBytes) return {};
    collecting=false;
    if (bytes.size()<16 || residual(bytes)) return {};
    std::string info;
    info.reserve(bytes.size());
    for (auto b:std::span(bytes).first(bytes.size()-3)) {
        char c=char(b&0x7f);
        info.push_back(c>=32 && c<127 ? c : ' ');
    }
    auto registration=info.substr(1,7), label=info.substr(9,2);
    Message result{"ACARS · "+registration+" · "+label+" · "+info.substr(12),registration};
    result.raw=bytes;
    return result;
}
AcarsReceiver::AcarsReceiver(double rate) : to12k_(rate,12000,4400) {
    for (size_t i=0;i<10;++i) window_[i]=std::sin(kPi*(i+.5)/10.);
}
void AcarsReceiver::feed(std::span<const cf32> iq,const Report& report) {
    envelope_.resize(iq.size());
    std::transform(iq.begin(), iq.end(), envelope_.begin(), [](auto z){return std::abs(z);});
    to12k_.process(envelope_.data(),envelope_.size(),audio_);
    static const auto rotation=std::polar(1.,-kTwoPi*1800/12000.);
    constexpr std::array<std::complex<double>,4> quadrants{{{1.,0.},{0.,-1.},{-1.,0.},{0.,1.}}};
    for (auto x:audio_) {
        dc_+=.015*(x-dc_);
        taps_[position_%10]=(x-dc_)*oscillator_; oscillator_*=rotation;
        if ((position_&65535)==0) oscillator_/=std::abs(oscillator_);
        std::complex<double> eye{};
        for (size_t i=0;i<10;++i) eye+=window_[i]*taps_[(position_+1+i)%10];
        eye*=quadrants[(position_/5)%4];
        auto& slice=slices_[position_%5];
        auto aligned=eye*std::polar(1.,-slice.angle);
        double error=std::remainder(std::arg(aligned),kPi);
        slice.drift=std::clamp(slice.drift+.001*error,-.1,.1);
        slice.angle=std::remainder(slice.angle+slice.drift+.15*error,kTwoPi);
        if (auto message=slice.bit(aligned.real()>0); message && position_>reportedAt_+25) {
            reportedAt_=position_; report(std::move(*message));
        }
        ++position_;
    }
}
}
