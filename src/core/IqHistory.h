#pragma once
#include "core/Types.h"
#include <algorithm>
#include <span>
#include <vector>

namespace sdrx {
// Access is serialized by the engine's source lock. Store corrected samples
// from one continuous reception format, with a hard cap independent of rate.
class IqHistory {
public:
    struct Snapshot { std::vector<cf32> iq; double rate, center; };
    void enable(bool enabled) { enabled_=enabled; reset(); if (!enabled) std::vector<cf32>().swap(ring_); }
    void reset() { count_=cursor_=0; rate_=center_=0; }
    bool enabled() const { return enabled_; }
    double seconds() const { return rate_>0 ? count_/rate_ : 0.; }
    void push(std::span<const cf32> block,double rate,double center) {
        if (!enabled_ || block.empty() || !(rate>=1000 && rate<=1e8) || !validReceiveFrequency(center)) return;
        if (rate_!=rate || center_!=center) {
            reset(); rate_=rate; center_=center;
            ring_.resize(std::min<size_t>(size_t(rate*8),4*1024*1024));
        }
        if (block.size()>ring_.size()) block=block.last(ring_.size());
        const auto first=std::min(block.size(),ring_.size()-cursor_);
        std::copy_n(block.begin(),first,ring_.begin()+cursor_);
        std::copy(block.begin()+first,block.end(),ring_.begin());
        cursor_=(cursor_+block.size())%ring_.size(); count_=std::min(count_+block.size(),ring_.size());
    }
    Snapshot snapshot() const {
        Snapshot result{{},rate_,center_}; if (!count_) return result;
        result.iq.reserve(count_);
        auto start=(cursor_+ring_.size()-count_)%ring_.size(), first=std::min(count_,ring_.size()-start);
        result.iq.insert(result.iq.end(),ring_.begin()+start,ring_.begin()+start+first);
        result.iq.insert(result.iq.end(),ring_.begin(),ring_.begin()+(count_-first));
        return result;
    }
private:
    bool enabled_=false;
    std::vector<cf32> ring_;
    size_t cursor_=0,count_=0;
    double rate_=0,center_=0;
};
}
