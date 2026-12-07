#pragma once
#include "dsp/Fft.h"
#include <array>
#include <span>
namespace sdrx {
// Critically sampled uniform DFT analysis bank. Fold the low-pass prototype
// into the phase branches, then transform all bins once per M input frames.
class AnalysisBank {
public:
    static constexpr int bins=32, depth=12, length=bins*depth;
    AnalysisBank() : fft_(bins) {
        double sum=0;
        for (int i=0;i<length;++i) {
            const double t=i-(length-1)*.5, fc=.43/bins;
            taps_[i]=float(std::sin(kTwoPi*fc*t)/(kPi*t)*(.42-.5*std::cos(kTwoPi*i/(length-1))+.08*std::cos(2*kTwoPi*i/(length-1)))); sum+=taps_[i];
        }
        for(auto& t:taps_) t/=float(sum);
    }
    // Use only the flat portion of a bin. A transition-band or wide channel
    // stays on its independent full-rate converter.
    static int channelBin(double offset, double bandwidth, double rate) {
        const double spacing = rate / bins;
        if (spacing < 48000 || !(bandwidth > 0) || !std::isfinite(offset) || std::abs(offset) > rate / 2) return -1;
        const int bin = static_cast<int>(std::round(offset / spacing));
        if (bin < -bins / 2 || bin >= bins / 2 || std::abs(offset - bin * spacing) + bandwidth / 2 > .31 * spacing) return -1;
        return (bin + bins) % bins;
    }
    template<class Sink> void process(std::span<const cf32> data,Sink&& sink) {
        for (auto v:data) {
            history_[pos_++]=v; if (pos_==length) pos_=0;
            if (++phase_<bins) continue; phase_=0;
            work_.fill({});
            for(int j=0;j<length;++j) work_[j%bins]+=history_[(pos_+j)%length]*taps_[length-1-j];
            fft_.forward(work_.data()); sink(work_);
        }
    }
private:
    Fft fft_; std::array<float,length> taps_{}; std::array<cf32,length> history_{}; std::array<cf32,bins> work_{}; int pos_=0,phase_=0;
};
}
