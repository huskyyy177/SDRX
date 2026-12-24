#pragma once
#include "core/SharedIq.h"
#include "core/Preroll.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace sdrx {
// One producer, multiple independent cursors. Sockets never run on an acquisition or DSP thread.
class SampleBroadcast {
public:
    struct Block {
        std::uint64_t sequence, session;
        double rate, center;
        std::vector<float> pairs;
        RfBlockState rf{};
        std::size_t inputCount=0;
        double inputRate=0;
        std::chrono::steady_clock::time_point publishedAt;
    };
    class Reader {
        friend class SampleBroadcast;
        SampleBroadcast& feed_;
        std::uint64_t next_;
        Reader(SampleBroadcast& feed, std::uint64_t next) : feed_(feed), next_(next) {}
    public:
        Reader(const Reader&) = delete;
        ~Reader() { std::lock_guard lock(feed_.mutex_); if (--feed_.readers_ == 0) feed_.blocks_.clear(); }
        std::shared_ptr<const Block> read(std::chrono::milliseconds timeout, std::uint64_t& skipped) {
            std::unique_lock lock(feed_.mutex_);
            const auto ready = [&] { return !feed_.blocks_.empty() && feed_.blocks_.back()->sequence >= next_; };
            if (!ready() && (timeout.count()==0 || !feed_.changed_.wait_for(lock,timeout,ready))) return {};
            const auto first = feed_.blocks_.front()->sequence;
            skipped = first > next_ ? first - next_ : 0;
            next_ += skipped;
            return feed_.blocks_[static_cast<std::size_t>(next_++ - first)];
        }
    };
    std::unique_ptr<Reader> subscribe() {
        std::lock_guard lock(mutex_);
        if (readers_ >= 8) return {};
        auto reader=std::unique_ptr<Reader>(new Reader(*this,next_));
        ++readers_; return reader;
    }
    void restart() { std::lock_guard lock(mutex_); blocks_.clear(); ++session_; }
    void publish(const void* pairs, std::size_t frames, double rate, double center,
                 const RfBlockState& rf={}, std::size_t inputCount=0, double inputRate=0) {
        if (!readers_.load(std::memory_order_relaxed) || !frames) return;
        auto block=std::make_shared<Block>();
        block->publishedAt=std::chrono::steady_clock::now();
        block->pairs.resize(frames*2);
        std::memcpy(block->pairs.data(),pairs,frames*2*sizeof(float));
        block->rate=rate; block->center=center;
        block->rf=rf; block->inputCount=inputCount; block->inputRate=inputRate;
        {
            std::lock_guard lock(mutex_);
            if (!readers_) return;
            block->sequence=next_++; block->session=session_;
            if (blocks_.size()==32) blocks_.pop_front();
            blocks_.push_back(std::move(block));
        }
        changed_.notify_all();
    }
private:
    std::atomic<unsigned> readers_{0};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::shared_ptr<const Block>> blocks_;
    std::uint64_t next_=0,session_=0;
};
struct ReceiverBroadcast { SampleBroadcast iq, audio; std::shared_ptr<SharedIq> sharedIq; };
} // namespace sdrx
