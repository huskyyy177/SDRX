#pragma once
#include "core/RecordingTimeline.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <vector>

namespace sdrx {
// Append-only pages. A snapshot pins at most 32 MiB and copies only its page
// references. Writers may fill unused positions, never change a pinned prefix.
class IqHistory {
    static constexpr std::size_t pageSize=8192;
    using Page=std::array<cf32,pageSize>;
public:
    explicit IqHistory(double duration=8.):duration_(duration){}
    struct Snapshot { std::vector<cf32> iq; double rate, center; std::optional<RfBlockState> first; };
    struct Frozen {
        std::vector<std::shared_ptr<const Page>> pages;
        std::size_t offset=0,count=0;
        std::uint64_t cursor=0;
        double rate=0,center=0;
        std::optional<RfBlockState> first;
        template<class Visitor> bool visit(Visitor&& visitor) const {
            auto remaining=count,start=offset;
            for (const auto& page:pages) {
                const auto n=std::min(remaining,pageSize-start);
                if (!visitor(std::span<const cf32>(*page).subspan(start,n))) return false;
                remaining-=n;start=0;
            }
            return remaining==0;
        }
        Snapshot copy() const {
            Snapshot result{{},rate,center,first};
            result.iq.reserve(count);
            visit([&](auto block){result.iq.insert(result.iq.end(),block.begin(),block.end());return true;});
            return result;
        }
    };
    void enable(bool enabled) {enabled_=enabled;reset();}
    void reset() {pages_.clear();offset_=count_=capacity_=0;rate_=center_=0;anchor_.reset();received_=0;}
    bool enabled() const {return enabled_;}
    // Local monotonically increasing sample cursor. This survives a gap or
    // a history reset, and is independent of a hardware clock or file seek.
    std::uint64_t cursor() const {return cursor_;}
    double seconds() const {return rate_>0 ? count_/rate_ : 0.;}
    void push(std::span<const cf32> block,double rate,double center,std::optional<RfBlockState> rf={}) {
        if (!enabled_ || block.empty() || !(rate>=1000 && rate<=1e8) || !validReceiveFrequency(center)) return;
        if (rate_!=rate || center_!=center || (rf && (rf->gap || (anchor_ && anchor_->revision!=rf->revision)))) {
            reset();rate_=rate;center_=center;
            capacity_=std::size_t(std::clamp(rate*duration_,0.,double(4*1024*1024)));
        }
        if (!capacity_) return;
        if (!received_) anchor_=rf;
        received_+=block.size();
        cursor_+=block.size();
        if (block.size()>capacity_) block=block.last(capacity_);
        const auto discard=count_+block.size()>capacity_ ? count_+block.size()-capacity_ : 0;
        offset_+=discard;count_-=discard;
        std::shared_ptr<Page> reuse;
        while (offset_>=pageSize) {
            if (pages_.front().use_count()==1) reuse=std::move(pages_.front());
            pages_.pop_front();offset_-=pageSize;
        }
        while (!block.empty()) {
            const auto cursor=(offset_+count_)%pageSize;
            if (!cursor) pages_.push_back(reuse ? std::move(reuse) : std::make_shared<Page>());
            const auto n=std::min(pageSize-cursor,block.size());
            std::copy_n(block.begin(),n,pages_.back()->begin()+cursor);
            block=block.subspan(n);count_+=n;
        }
    }
    Frozen freeze(std::size_t limit=4*1024*1024,std::uint64_t after=0) const {
        Frozen result;
        result.cursor=cursor_;
        result.count=std::min<std::uint64_t>(std::min(limit,count_),cursor_-std::min(after,cursor_));
        if (!result.count) return result;
        const auto start=offset_+count_-result.count;
        result.pages.assign(pages_.begin()+start/pageSize,pages_.end());
        result.offset=start%pageSize;result.rate=rate_;result.center=center_;
        if (anchor_) result.first=advanceRf(*anchor_,received_-result.count,rate_);
        return result;
    }
    Snapshot snapshot() const {return freeze().copy();}
private:
    std::optional<RfBlockState> anchor_;
    std::uint64_t received_=0,cursor_=0;
    double duration_;
    bool enabled_=false;
    std::deque<std::shared_ptr<Page>> pages_;
    size_t offset_=0,count_=0,capacity_=0;
    double rate_=0,center_=0;
};
}
