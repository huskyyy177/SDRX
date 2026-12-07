#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <optional>
#include <vector>

namespace sdrx {
struct RfBlockState {
    double centerHz, ppm;
    std::optional<std::int64_t> deviceTimeNs;
};
struct HistoryBlock { std::vector<char> bytes; std::optional<RfBlockState> rf; };

// Whole stereo-float (or complex-float) blocks. Take transfers ownership to
// the disk thread; historical IQ never competes for the bounded live queue.
class Preroll {
public:
    void clear() { blocks_.clear(); bytes_=0; rate_=0; }
    double seconds() const { return rate_>0 ? bytes_/(8.*rate_) : 0; }
    void append(const void* data, size_t frames, double rate, unsigned seconds,
                std::optional<RfBlockState> rf={}) {
        if (!seconds || !data || !frames || !(rate>=1000 && rate<=100e6)) return;
        const auto cap=std::min<size_t>(size_t(rate*std::min(seconds,30u))*8,96u<<20);
        if (rate!=rate_ || (!blocks_.empty() && discontinuity(blocks_.back(),rf,rate))) clear();
        rate_=rate;
        auto n=frames*8;
        if (n>cap) { clear(); return; }
        while (!blocks_.empty() && bytes_+n>cap) { bytes_-=blocks_.front().bytes.size(); blocks_.pop_front(); }
        auto& b=blocks_.emplace_back(); b.rf=rf; b.bytes.resize(n);
        std::memcpy(b.bytes.data(),data,n); bytes_+=n;
    }
    std::deque<HistoryBlock> take() { std::deque<HistoryBlock> out; out.swap(blocks_); clear(); return out; }
private:
    static bool discontinuity(const HistoryBlock& prev,const std::optional<RfBlockState>& next,double rate) {
        if (bool(prev.rf)!=bool(next)) return true;
        if (!next) return false;
        const auto& p=*prev.rf;
        if (p.centerHz!=next->centerHz || p.ppm!=next->ppm || bool(p.deviceTimeNs)!=bool(next->deviceTimeNs)) return true;
        if (!p.deviceTimeNs) return false;
        const auto a=*p.deviceTimeNs, b=*next->deviceTimeNs;
        const auto delta=b>=a ? double(std::uint64_t(b)-std::uint64_t(a)) : -double(std::uint64_t(a)-std::uint64_t(b));
        return std::abs(delta-prev.bytes.size()/8*1e9/rate)>std::max(2.,0.6e9/rate);
    }
    std::deque<HistoryBlock> blocks_;
    size_t bytes_=0;
    double rate_=0;
};
}
