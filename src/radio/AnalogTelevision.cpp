#include "radio/AnalogTelevision.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
AtvWriter::AtvWriter(bool pal,double rate,const Bytes& picture)
    : format_{pal},step_(2*format_.lineRate()/rate),lineSeconds_(1/format_.lineRate()),picture_(picture) {
    if (!picture_.empty() && picture_.size()!=size_t(format_.width*format_.height()))
        throw std::invalid_argument("ATV 图像尺寸无效");
}
float AtvWriter::next() {
    const int fieldHalf=half_%format_.halfLines(), eq=format_.equalizers();
    const double halfTime=phase_*lineSeconds_*.5;
    const double lineTime=halfTime+(half_%2)*lineSeconds_*.5;
    float level=.75f;
    if (fieldHalf<3*eq) {
        const bool broad=fieldHalf>=eq && fieldHalf<2*eq;
        if (halfTime < (broad?lineSeconds_*.5-4.7e-6:2.35e-6)) level=1.f;
    } else if (lineTime<4.7e-6) level=1.f;
    else if (lineTime>=10.5e-6 && lineTime<lineSeconds_-1.5e-6) {
        const int row=(fieldHalf-format_.activeStart())/2;
        if (fieldHalf>=format_.activeStart() && row<format_.height()) {
            const int x=std::min(format_.width-1,int(format_.width*(lineTime-10.5e-6)/(lineSeconds_-12e-6)));
            const float luma=picture_.empty() ? (7-x*8/format_.width)/7.f : picture_[row*format_.width+x]/255.f;
            level-=.625f*luma;
        }
    }
    phase_+=step_;
    if (phase_>=1) {phase_-=1;half_=(half_+1)%(2*format_.halfLines());}
    return level;
}
AtvReader::AtvReader(bool pal,double rate) : format_{pal},rate_(rate),lineSamples_(rate/format_.lineRate()),
    peakFall_(std::exp(-1/(rate*.05))),delay_(size_t(std::ceil(2*lineSamples_))),fieldPixels_(format_.width*format_.height()) {}

void AtvReader::pulse(std::int64_t start,int length,const Picture& publish) {
    const double us=length*1e6/rate_;
    if (us>20 && us<31) {
        // The first broad pulse follows the field's equalizing pulse train.
        if (++broad_==1) {
            if (receivedLines_>=format_.height()-3) publish(fieldPixels_);
            field_=start-std::llround(format_.equalizers()*.5*lineSamples_);
            lastLine_=-1; receivedLines_=0;
            std::fill(fieldPixels_.begin(),fieldPixels_.end(),0);
        }
        return;
    }
    if (us<3.2 || us>6.4) return;
    broad_=0;
    if (field_<0) return;
    if (lastLine_>=0 && std::abs(double(start-lastLine_)-lineSamples_) < .12*lineSamples_) {
        const int row=int(std::floor((lastLine_-field_)/lineSamples_-format_.activeStart()*.5+.15));
        if (row>=0 && row<format_.height()) {
            const auto level=[&](double offset){return delay_[size_t(lastLine_+std::llround(offset))%delay_.size()];};
            const float blank=std::max(1e-9f,level(rate_*7.5e-6));
            for (int x=0;x<format_.width;++x) {
                const double offset=rate_*10.5e-6+(x+.5)*(lineSamples_-rate_*12e-6)/format_.width;
                const float luma=(blank-level(offset))/(blank*(.625f/.75f));
                fieldPixels_[row*format_.width+x]=std::uint8_t(std::clamp(luma,0.f,1.f)*255+.5f);
            }
            ++receivedLines_;
        }
    }
    lastLine_=start;
}
void AtvReader::feed(std::span<const cf32> iq,const Picture& publish) {
    for (auto sample:iq) {
        const float env=std::abs(sample);
        delay_[size_t(sample_)%delay_.size()]=env;
        peak_=std::max(env,float(peak_*peakFall_));
        if (env>peak_*.875f && peak_>1e-6f) pulseSize_=std::min(pulseSize_+1,int(2*lineSamples_));
        else if (pulseSize_) {pulse(sample_-pulseSize_,pulseSize_,publish);pulseSize_=0;}
        ++sample_;
    }
}
}
