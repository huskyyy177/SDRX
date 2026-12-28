#include "radio/GeoReceivers.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>

namespace sdrx::radio {
namespace {
// On-air byte scrambler sequence, repeated every 64 octets from frame offset zero.
constexpr std::uint8_t whitener[] = {
    0x96,0x83,0x3e,0x51,0xb1,0x49,0x08,0x98,0x32,0x05,0x59,0x0e,0xf9,0x44,0xc6,0x26,
    0x21,0x60,0xc2,0xea,0x79,0x5d,0x6d,0xa1,0x54,0x69,0x47,0x0c,0xdc,0xe8,0x5c,0xf1,
    0xf7,0x76,0x82,0x7f,0x07,0x99,0xa2,0x2c,0x93,0x7c,0x30,0x63,0xf5,0x10,0x2e,0x61,
    0xd0,0xbc,0xb4,0xb6,0x06,0xaa,0xf4,0x23,0x78,0x6e,0x3b,0xae,0xbf,0x7b,0x4c,0xc1};
unsigned le16(const std::uint8_t* p) { return p[0] | unsigned(p[1])<<8; }
double metres(const std::uint8_t* p) {
    const std::uint32_t raw=le16(p) | std::uint32_t(le16(p+2))<<16;
    return std::bit_cast<std::int32_t>(raw)*.01;
}
bool checkedBlock(std::span<const std::uint8_t> f, size_t at, unsigned type, unsigned len) {
    if (at+len+4>f.size() || f[at]!=type || f[at+1]!=len) return false;
    std::uint16_t crc=0xffff;
    for (auto v:f.subspan(at+2,len)) {
        crc^=std::uint16_t(v)<<8;
        for (int i=0;i<8;++i) crc=std::uint16_t((crc<<1)^((crc&0x8000)?0x1021:0));
    }
    return crc==le16(&f[at+2+len]);
}
}
std::optional<Message> readSonde(std::span<const std::uint8_t> f) {
    if (!checkedBlock(f,0x39,0x79,40) || !checkedBlock(f,0x112,0x7b,21) || f[0x126]<4) return {};
    Message m; m.raw.assign(f.begin(),f.end()); m.station.assign(f.begin()+0x3d,f.begin()+0x45);
    if (!std::all_of(m.station.begin(),m.station.end(),[](char c){return (c>='0' && c<='9') || (c>='A' && c<='Z');})) return {};
    const double x=metres(&f[0x114]), y=metres(&f[0x118]), z=metres(&f[0x11c]), p=std::hypot(x,y);
    constexpr double a=6378137., e2=.0066943799901413165;
    double phi=std::atan2(z,p*(1-e2)), n=a;
    for (int i=0;i<5;++i) {
        const double s=std::sin(phi);
        n=a/std::sqrt(1-e2*s*s); phi=std::atan2(z+e2*n*s,p);
    }
    const double altitude=p*std::cos(phi)+z*std::sin(phi)-a*std::sqrt(1-e2*std::sin(phi)*std::sin(phi));
    if (!(altitude>=-1000 && altitude<60000)) return {};
    m.traffic.altitudeFt=altitude/.3048;
    m.latitude=phi*180/kPi; m.longitude=std::atan2(y,x)*180/kPi;
    m.text=m.station+" · RS41 #"+std::to_string(le16(&f[0x3b]))+" · "+std::to_string(std::lround(altitude))+" m · GNSS "+std::to_string(f[0x126]);
    return m;
}
void SondeReceiver::bit(bool mark,const Report& report) {
    window_=(window_>>1) | (std::uint64_t(mark)<<63);
    constexpr std::uint64_t sync=0xf812962211cab610ULL;
    if (!index_) {
        if (window_==sync || window_==~sync) { inverted_=window_!=sync; index_=8; bitIndex_=0; }
        return;
    }
    if (!bitIndex_) bytes_[index_]=0;
    bytes_[index_]|=std::uint8_t((mark!=inverted_)<<bitIndex_);
    if (++bitIndex_!=8) return;
    bitIndex_=0; bytes_[index_]^=whitener[index_%64];
    if (++index_==bytes_.size()) { index_=0; if (auto fix=readSonde(bytes_)) report(std::move(*fix)); }
}
void SondeReceiver::feed(std::span<const cf32> samples,const Report& report) {
    for (auto s:samples) {
        const auto d=s*std::conj(previous_); previous_=s;
        filtered_+=std::min(1.,3*step_)*(std::arg(d)-filtered_);
        const bool mark=filtered_>0;
        if (mark!=previousSign_) { phase_-=.55*std::remainder(phase_,1.); if (phase_<0) phase_+=1; }
        previousSign_=mark;
        const double before=phase_; phase_+=step_;
        if (before<.5 && phase_>=.5) bit(mark,report);
        if (phase_>=1) phase_-=1;
    }
}
VorReceiver::VorReceiver(double rate) : rate_(rate), alpha_(-std::expm1(-kTwoPi*1600/rate)),
    subStep_(std::polar(1.,-kTwoPi*9960/rate)),toneStep_(std::polar(1.,-kTwoPi*30/rate)) {}
void VorReceiver::feed(std::span<const cf32> samples,const Report& report) {
    for (auto sample:samples) {
        const double am=std::abs(sample); signal_+=am;
        auto sideband=am*sub_; double variable=am;
        for (size_t j=0;j<filters_.size();++j) {
            sideband=filters_[j]+=alpha_*(sideband-filters_[j]);
            variable=envelope_[j]+=alpha_*(variable-envelope_[j]);
        }
        const double fm=std::arg(sideband*std::conj(previous_))*rate_/kTwoPi;
        previous_=sideband; variable_+=variable*tone_; reference_+=fm*tone_;
        sub_*=subStep_; tone_*=toneStep_;
        if (++count_<std::lround(rate_)) continue;
        // Matched AM and subcarrier filters cancel their common 30 Hz phase delay.
        if (signal_>1e-5 && std::abs(variable_)>.025*signal_ && std::abs(reference_)>70*count_) {
            Message m; m.radial=std::fmod(std::arg(reference_*std::conj(variable_))*180/kPi+360.,360.);
            char angle[24]; std::snprintf(angle,sizeof(angle),"%.1f°",*m.radial);
            m.text=std::string("VOR · 磁径向 ")+angle; report(std::move(m));
        }
        count_=0; signal_=0; variable_=reference_={}; sub_/=std::abs(sub_); tone_/=std::abs(tone_);
    }
}
}
