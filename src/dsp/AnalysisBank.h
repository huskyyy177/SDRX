// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dsp/Fft.h"
#include "dsp/DspUtil.h"
#include <algorithm>
#include <array>
#include <bit>
#include <span>
#include <stdexcept>

namespace sdrx {

struct BankChannel {
    double offset=0,width=0;
    bool operator==(const BankChannel&) const = default;
};
struct BankPlan {
    int bins=0, oversampling=1, eligible=0;
    int hop() const {return bins/oversampling;}
    bool operator==(const BankPlan&) const = default;
};

// Uniform DFT bank with critical or 2x oversampled analysis. The sample
// clock of a decimated bin is rate / hop, its center spacing is rate / M.
class AnalysisBank {
public:
    static constexpr int bins=32, maxBins=256;
    explicit AnalysisBank(int size=bins,int oversampling=1)
        : size_(checked(size,oversampling)),hop_(size_/oversampling),
          length_(size_*(oversampling==1 ? 12 : 20)),fft_(size_),
          taps_(designLowpass(length_+1,(oversampling==1 ? .43 : .72)/size_,WindowType::Blackman)),
          history_(2*(length_+1)) {}
    int channels() const {return size_;}
    int hop() const {return hop_;}
    static int channelBin(double offset,double bandwidth,double rate,int size=bins,int oversampling=1) {
        if (size<16 || size>maxBins || !(rate>0 && std::isfinite(rate))) return -1;
        const double spacing=rate/size;
        if (spacing*oversampling<48000 || !(bandwidth>0) || !std::isfinite(offset) ||
            std::abs(offset)+bandwidth*.5>rate*.5) return -1;
        const int bin=int(std::round(offset/spacing));
        const auto flat=oversampling==1 ? .31 : .55;
        if (bin < -size/2 || bin>=size/2 || std::abs(offset-bin*spacing)+bandwidth*.5>flat*spacing) return -1;
        return (bin+size)%size;
    }
    static BankPlan select(double rate,std::span<const BankChannel> channels) {
        BankPlan best;
        double score=0;
        if (std::count_if(channels.begin(),channels.end(),[](const auto& c){return c.width>0;})<4) return best;
        for (int m=16;m<=maxBins;m*=2) for (int os:{1,2}) {
            if (rate*os<m*48000.) continue;
            int count=0;
            for (const auto& c:channels) if (c.width>0 && channelBin(c.offset,c.width,rate,m,os)>=0) ++count;
            if (count<4) continue;
            // Additional shared channels pay for the extra overlap work.
            // Prefer a critically sampled bank on otherwise equivalent layouts.
            const double merit=count*(1.-double(os)/m)-(os==2 ? 1.25 : 0.);
            if (merit>score) {score=merit;best={m,os,count};}
        }
        return best;
    }
    template<class Sink> void process(std::span<const cf32> data,Sink&& sink) {
        for (auto value:data) {
            const int length=length_+1;
            history_[pos_]=history_[pos_+length]=value;
            if (++pos_==length) pos_=0;
            if (++phase_<hop_) continue;
            phase_=0;
            auto* work=fft_.input();
            std::fill_n(work,size_,cf32{});
            // Shift the branch origin to the absolute sample phase. This
            // removes the half-hop sign alternation of odd oversampled bins.
            const auto* samples=history_.data()+pos_;
            const int mask=size_-1;
            for (int j=0;j<=length_;++j) work[(origin_+j)&mask]+=samples[j]*taps_[length_-j];
            origin_=(origin_+hop_)&mask;
            sink(std::span<const cf32>(fft_.executePrepared(),size_));
        }
    }
private:
    static int checked(int n,int overlap) {
        if (n<16 || n>maxBins || !std::has_single_bit(unsigned(n)) || (overlap!=1 && overlap!=2))
            throw std::invalid_argument("Invalid polyphase bank");
        return n;
    }
    int size_,hop_,length_;
    Fft fft_;
    std::vector<float> taps_;
    std::vector<cf32> history_;
    int pos_=0,phase_=0,origin_=0;
};
} // namespace sdrx
