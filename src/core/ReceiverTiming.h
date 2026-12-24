#pragma once

#include "core/SpscRingBuffer.h"
#include <array>
#include <atomic>
#include <chrono>
#include <limits>

namespace sdrx {

inline std::uint64_t newReceiverId() {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1,std::memory_order_relaxed);
}
inline std::int64_t monotonicNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct LatencyStats {
    std::uint64_t total=0;
    unsigned samples=0;
    double spanMs=0,p50Ms=0,p95Ms=0,p99Ms=0,maxMs=0;
};

struct FrameCadence {
    double fps = 0;
    unsigned gapP95Ms = 0, gapMaxMs = 0;
};

// One writer per checkpoint. The callback only stores an atomic pair of
// 32-bit millisecond time and microsecond duration. Readers sort a local copy.
class LatencyWindow {
public:
    static constexpr unsigned capacity=512;
    void reset() { published_.store(0,std::memory_order_release); }
    void observe(std::int64_t inputNs,std::int64_t endNs=monotonicNs()) noexcept {
        if (!inputNs || endNs<inputNs) return;
        const auto us=std::min<std::uint64_t>((endNs-inputNs)/1000,UINT32_MAX);
        const auto index=published_.load(std::memory_order_relaxed);
        values_[index%values_.size()].store((std::uint64_t(endNs/1000000)<<32)|us,std::memory_order_relaxed);
        published_.store(index+1,std::memory_order_release);
    }
    LatencyStats stats() const {
        LatencyStats result;
        std::array<std::uint32_t,capacity> sorted;
        for (int attempt=0;attempt<3;++attempt) {
            result.total=published_.load(std::memory_order_acquire);
            if (!result.total) return {};
            const auto n=unsigned(std::min<std::uint64_t>(result.total,capacity));
            std::uint32_t first=0,last=0;
            for (unsigned i=0;i<n;++i) {
                const auto pair=values_[(result.total-n+i)%values_.size()].load(std::memory_order_relaxed);
                if (!i) first=std::uint32_t(pair>>32);
                last=std::uint32_t(pair>>32);
                sorted[i]=std::uint32_t(pair);
            }
            if (result.total!=published_.load(std::memory_order_acquire)) continue;
            result.samples=n;result.spanMs=std::uint32_t(last-first);
            std::sort(sorted.begin(),sorted.begin()+n);
            const auto rank=[&](unsigned p) { return sorted[(n*p+99)/100-1]*.001; };
            result.p50Ms=rank(50);result.p95Ms=rank(95);result.p99Ms=rank(99);result.maxMs=rank(100);
            return result;
        }
        return {};
    }
    // Derive cadence from the existing end timestamps, so the render thread
    // never has to record a second event or calculate a rate. Ignore old
    // frames after a pause, even if the 512-slot ring has not filled up yet.
    FrameCadence recentCadence(std::int64_t nowNs = 0) const {
        std::array<unsigned, capacity> gaps;
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto total = published_.load(std::memory_order_acquire);
            if (total < 2) return {};
            const auto now = std::uint32_t((nowNs ? nowNs : monotonicNs()) / 1000000);
            const auto limit = std::min<std::uint64_t>(total, capacity);
            unsigned count = 0, newest = 0, previous = 0;
            for (unsigned i = 0; i < limit; ++i) {
                const auto pair = values_[(total - 1 - i) % values_.size()].load(std::memory_order_relaxed);
                const auto age = std::uint32_t(now - std::uint32_t(pair >> 32));
                if (age > 2000) break;
                if (i) gaps[count++] = age - previous;
                else newest = age;
                previous = age;
            }
            if (total != published_.load(std::memory_order_acquire)) continue;
            if (!count || previous == newest) return {};
            std::sort(gaps.begin(), gaps.begin() + count);
            return {1000. * count / (previous - newest), gaps[(count * 95 + 99) / 100 - 1], gaps[count - 1]};
        }
        return {};
    }
private:
    std::array<std::atomic<std::uint64_t>,capacity+1> values_{}; // don't overwrite a published slot before advancing
    std::atomic<std::uint64_t> published_{0};
};

// Timestamp runs share sample positions with the data ring. The producer
// publishes the marker first. Losing a marker omits a timing observation,
// never delays playback or assigns an adjacent block's time to these samples.
class InputMarks {
    struct Mark { std::uint64_t begin,end; std::int64_t ns; };
    SpscRingBuffer<Mark> marks_{4096};
public:
    void reset() {marks_.reset();}
    void append(std::uint64_t begin,std::size_t count,std::int64_t ns) {
        if (!count || !ns) return;
        const Mark mark{begin,begin+count,ns};
        marks_.write(&mark,1);
    }
    // Limit a spectrum read to one source block, even with fragmented input.
    std::size_t contiguous(std::uint64_t begin,std::size_t wanted) const {
        const auto view=marks_.readWindow();
        if (!view.count) return wanted;
        const auto& first=view[0];
        const auto stop=first.begin>begin ? first.begin : first.end;
        return stop>begin ? std::min<std::size_t>(stop-begin,wanted) : wanted;
    }
    std::int64_t consumeThrough(std::uint64_t end) {
        const auto view=marks_.readWindow();
        std::size_t used=0;
        std::int64_t stamp=0;
        while (used<view.count) {
            const auto& mark=view[used];
            if (mark.begin>=end) break;
            if (end<=mark.end) stamp=mark.ns;
            if (mark.end>end) break;
            ++used;
        }
        if (used) marks_.discard(used);
        return stamp;
    }
};

// Frames may outlive their source. Holding the old session here prevents a
// queued swap or late UI event from affecting a restarted receiver.
struct SpectrumTiming {
    LatencyWindow published,presented;
    std::atomic<std::int64_t> lastSwapInput{0};
    void swapped(std::int64_t inputNs) {
        if (inputNs>lastSwapInput.load(std::memory_order_relaxed)) {
            lastSwapInput.store(inputNs,std::memory_order_relaxed);
            presented.observe(inputNs);
        }
    }
};

} // namespace sdrx
