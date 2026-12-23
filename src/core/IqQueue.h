#pragma once
#include "core/SampleEvents.h"
#include "core/SpscRingBuffer.h"
#include <utility>

namespace sdrx {
// Sparse monotonic marks for asynchronous sources. The producer publishes a
// mark before the following data. The consumer freezes available data first,
// then looks for marks, so a concurrent write cannot be read across a gap.
class IqQueue {
    struct Mark { std::uint64_t position; SampleGap gap; };
    SpscRingBuffer<cf32> data_;
    SpscRingBuffer<Mark> marks_{1024};
    std::uint64_t head_=0,tail_=0;
    SampleGap pending_,last_;
    Mark next_{};
    bool marked_=false;
public:
    explicit IqQueue(std::size_t capacity):data_(capacity){}
    std::size_t capacity() const { return data_.capacity(); }
    std::size_t readAvailable() const { return data_.readAvailable(); }
    std::size_t writeAvailable() const {
        return pending_ && !marks_.writeAvailable() ? 0 : data_.writeAvailable();
    }
    void reset() {
        data_.reset(); marks_.reset(); head_=tail_=0; marked_=false; pending_={};
        // last_ belongs to the read that just returned, even during a retune.
    }
    void mark(SampleGap gap) { pending_.merge(gap); }
    void drop(std::size_t count) { if (count) pending_.add(Gap::LocalQueue,count); }
    std::size_t write(const cf32* src,std::size_t count) {
        const auto n=std::min(count,writeAvailable());
        if (pending_ && n) {
            const Mark mark{head_,std::exchange(pending_,{})};
            marks_.write(&mark,1);
        }
        data_.write(src,n); head_+=n;
        drop(count-n);
        return n;
    }
    // Returns zero for a mark immediately at the head of the unread data.
    std::size_t untilGap() {
        const auto available=data_.readAvailable();
        if (!marked_) marked_=marks_.read(&next_,1)==1;
        return marked_ ? std::min<std::size_t>(available,next_.position-tail_) : available;
    }
    std::size_t read(cf32* dst,std::size_t count) {
        if (!count || !data_.readAvailable()) return 0;
        auto n=untilGap();
        last_={};
        if (!n && marked_ && next_.position==tail_) {
            last_=next_.gap; marked_=false; n=untilGap();
        }
        const auto copied=data_.read(dst,std::min(count,n)); tail_+=copied;
        return copied;
    }
    SampleGap lastGap() const { return last_; }
};
} // namespace sdrx
