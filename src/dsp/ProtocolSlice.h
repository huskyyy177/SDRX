#pragma once
#include "core/Types.h"
#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <vector>
namespace sdrx {
struct SliceResult { double baud=0; std::string bits; int preamble=-1; std::vector<float> wave, eye; };
inline SliceResult sliceProtocol(std::span<const cf32> data,double rate,bool fsk,double level,double baud) {
    SliceResult out;
    if (data.size()<32 || !(rate>0) || !(level>=0 && level<=1) || !(baud>=0 && baud<=rate/2)) return out;
    std::vector<float> values; values.reserve(data.size());
    for (size_t i=1;i<data.size();++i) { float x=fsk?std::arg(data[i]*std::conj(data[i-1])):std::abs(data[i]); if(!std::isfinite(x)) return {}; values.push_back(x); }
    auto sorted=values; std::sort(sorted.begin(),sorted.end());
    const float lo=sorted[sorted.size()/32], hi=sorted[sorted.size()-1-sorted.size()/32];
    if (!(hi-lo>1e-7f)) return out;
    struct Run {bool value; int length;}; std::vector<Run> runs;
    bool bit=values.front()>lo+(hi-lo)*level;
    for(auto& x:values) {
        x=std::clamp((x-lo)/(hi-lo),0.f,1.f);
        if (x>std::min(.999,level+.025)) bit=true; else if(x<std::max(.001,level-.025)) bit=false;
        if(runs.empty() || runs.back().value!=bit) runs.push_back({bit,1}); else ++runs.back().length;
    }
    const auto width=std::min<size_t>(512,values.size());
    for(size_t i=0;i<width;++i) out.wave.push_back(values[i*values.size()/width]);
    std::vector<int> lengths; for(size_t i=1;i+1<runs.size();++i) if(runs[i].length>=2) lengths.push_back(runs[i].length);
    double period=baud>0 ? rate/baud : 0;
    if(!period && lengths.size()>=4) {
        std::sort(lengths.begin(),lengths.end()); double best=.18;
        for (size_t i=0;i<lengths.size();i+=std::max<size_t>(1,lengths.size()/24)) for (int n=1;n<=4;++n) {
            double p=double(lengths[i])/n; if(p<2) continue; double score=0;
            for(int len:lengths) { double q=len/p; if(q>=.75 && q<=32) score+=std::max(0.,1-4*std::abs(q-std::round(q)))/(1+.09*(std::round(q)-1)); }
            score/=lengths.size(); if(score>best+1e-8) { best=score; period=p; }
        }
    }
    if (!(period>=2)) return out;
    // Refine a run-length estimate by fitting the observed transition times to
    // integer symbol counts. Exclude incomplete first and last runs.
    if (!baud && runs.size() >= 6) {
        double xy=0, xx=0, k=0, elapsed=0;
        for (std::size_t j=1; j+1<runs.size(); ++j) {
            const auto units=std::round(runs[j].length / period);
            if (units < 1 || std::abs(runs[j].length-units*period) > .28*period) { k=0; elapsed=0; continue; }
            k+=units; elapsed+=runs[j].length; xy+=k*elapsed; xx+=k*k;
        }
        if (xx && xy/xx >= 2 && std::abs(xy/xx-period)<.15*period) period=xy/xx;
    }
    out.baud=rate/period;
    // Align all traces to one edge. Fold successive two-symbol windows onto
    // 65 display points with linear interpolation, at most 32 windows.
    for (double start=runs.front().length; start+2*period+1<values.size() && out.eye.size()<32*65; start+=2*period) {
        for (int p=0; p<=64; ++p) {
            const double sample=start+p*period/32.; const auto i=std::size_t(sample);
            out.eye.push_back(std::lerp(values[i],values[i+1],float(sample-i)));
        }
    }
    for(auto r:runs) {
        const auto n=std::clamp<long>(std::lround(r.length/period),0,long(2048-out.bits.size()));
        out.bits.append(size_t(n),r.value?'1':'0'); if(out.bits.size()==2048) break;
    }
    int alternating=1; for(size_t i=1;i<out.bits.size();++i) { alternating=out.bits[i]!=out.bits[i-1]?alternating+1:1; if(alternating>=8) {out.preamble=int(i)-7;break;} }
    return out;
}
}
