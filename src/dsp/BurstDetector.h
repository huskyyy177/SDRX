#pragma once
#include "dsp/SpectrumEngine.h"
#include <algorithm>
#include <cmath>
namespace sdrx {
struct BurstPeak { double hz; float db; };
// Wideband occupancy, with frequency clustering and start-edge detection.
// Learn already-present carriers at arm time; they are not new bursts.
class BurstDetector {
public:
    std::vector<BurstPeak> present, rising;
    void reset() { present.clear(); rising.clear(); held_.clear(); center_=rate_=0; }
    void observe(const SpectrumFrame& f,double width,float margin,double time) {
        rising.clear(); present.clear(); const auto& bins=f.peakInput();
        if (bins.size()<16 || !(f.sampleRate>0)) return;
        const auto step=f.sampleRate/bins.size();
        if (center_!=f.centerFrequency || rate_!=f.sampleRate || size_!=bins.size()) {
            held_.clear(); center_=f.centerFrequency; rate_=f.sampleRate; size_=bins.size(); armedAt_=time;
        }
        // A bounded representative median is enough for the wideband floor.
        std::vector<float> sample; const auto stride=std::max<size_t>(1,bins.size()/512);
        for (size_t i=0;i<bins.size();i+=stride) if (std::isfinite(bins[i])) sample.push_back(bins[i]);
        if (sample.empty()) return; auto mid=sample.begin()+sample.size()/2; std::nth_element(sample.begin(),mid,sample.end());
        const float threshold=*mid+margin;
        for (size_t i=1;i+1<bins.size();) {
            if (!(bins[i]>=threshold)) { ++i; continue; }
            auto first=i,best=i; while (++i<bins.size() && bins[i]>=threshold) if (bins[i]>bins[best]) best=i;
            const auto hz=center_+(double(best)-bins.size()/2.)*step;
            if ((i-first)*step>width*1.6 || std::abs(hz-center_)<step*2 || std::abs(hz-center_)>(rate_-width)/2) continue;
            present.push_back({hz,bins[best]});
        }
        std::sort(present.begin(),present.end(),[](auto a,auto b){return a.db>b.db;}); if(present.size()>128) present.resize(128);
        // Slow FFTs can take several seconds per frame. A gap in observations
        // alone is not a falling edge: require at least one absent frame.
        std::erase_if(held_,[&](const Held& h){return h.absent && time-h.seen>1.3;});
        for (auto& h : held_) h.absent = true;
        for (auto p:present) {
            const auto match=std::find_if(held_.begin(),held_.end(),[&](auto& h){return std::abs(h.hz-p.hz)<std::max(step*3,width*.7);});
            if (match!=held_.end()) { match->seen=time; match->absent=false; continue; }
            if (held_.size()>=256) continue;
            held_.push_back({p.hz,time}); if (time-armedAt_>=.5) rising.push_back(p);
        }
    }
private:
    struct Held { double hz,seen; bool absent=false; }; std::vector<Held> held_;
    double center_=0,rate_=0,armedAt_=0; size_t size_=0;
};
}
