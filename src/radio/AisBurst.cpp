#include "radio/AisBurst.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
AisBurst::AisBurst(std::string_view mmsi,int dac,int function,std::string_view hex,double rate) : step_(9600/rate) {
    if (mmsi.size()!=9 || mmsi=="000000000" || !std::all_of(mmsi.begin(),mmsi.end(),[](char c){return c>='0' && c<='9';}))
        throw std::invalid_argument("AIS 需要九位台站 MMSI");
    if (dac<0 || dac>1023 || function<0 || function>63) throw std::invalid_argument("AIS 应用标识超出范围");
    Bytes data; unsigned count=0;
    auto field=[&](unsigned value,unsigned width) {
        for (int i=int(width)-1;i>=0;--i) {
            if (!(count%8)) data.push_back(0);
            data.back()|=std::uint8_t(((value>>i)&1)<<(7-count%8)); ++count;
        }
    };
    field(8,6);field(0,2);field(unsigned(std::stoul(std::string(mmsi))),30);field(0,2);field(dac,10);field(function,6);
    int high=-1;
    for (unsigned char c:hex) {
        if (std::isspace(c)) continue;
        int v=c>='0' && c<='9' ? c-'0' : std::toupper(c)-'A'+10;
        if (!std::isxdigit(c)) throw std::invalid_argument("AIS 应用数据需要完整的十六进制字节");
        if (high<0) high=v; else {field((high<<4)|v,8); high=-1;}
    }
    if (high>=0 || data.size()<=7 || data.size()>21) throw std::invalid_argument("AIS 单时隙应用数据为 1–14 字节");
    auto fcs=frameCrc(data);data.push_back(std::uint8_t(fcs));data.push_back(std::uint8_t(fcs>>8));
    Bytes bits;
    auto flag=[&]{for(int b=0;b<8;++b) bits.push_back((0x7e>>b)&1);};
    for(int i=0;i<24;++i) bits.push_back(i&1);
    flag(); unsigned ones=0;
    for (auto octet:data) for (int b=0;b<8;++b) {
        const bool one=(octet>>b)&1; bits.push_back(one); ones=one?ones+1:0;
        if (ones==5) { bits.push_back(0); ones=0; }
    }
    flag(); if (bits.size()+8>256) throw std::invalid_argument("比特填充后超出单时隙，请缩短应用数据");
    bool level=true; for (auto bit:bits) { if (!bit) level=!level; levels_.push_back(level); }
    // A Gaussian filter convolved with a one-bit rectangle, BT=.4, h=.5.
    const double alpha=std::sqrt(2.)*kPi*.4/std::sqrt(std::log(2.));
    for (size_t p=0;p<shape_.size();++p) for (int k=-2;k<=2;++k) {
        const double t=double(p)/shape_.size()-k;
        shape_[p][k+2]=.5*(std::erf(alpha*t)-std::erf(alpha*(t-1)));
    }
}
cf32 AisBurst::next() {
    const int index=int(clock_);
    if (index>=int(levels_.size())) return {};
    const auto& taps=shape_[size_t((clock_-index)*shape_.size())];
    double f=0;
    for (int k=-2;k<=2;++k) f+=taps[k+2]*(levels_[std::clamp(index+k,0,int(levels_.size())-1)]?1:-1);
    phase_=std::remainder(phase_+kPi*.5*step_*f,kTwoPi);
    const double envelope=std::min({1.,clock_/2,(levels_.size()-clock_)/2});
    clock_+=step_; return std::polar(float(envelope),float(phase_));
}
}
