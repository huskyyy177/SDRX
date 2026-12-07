#pragma once
#include "dsp/StreamKernels.h"
#include <algorithm>
#include <span>
#include <vector>

namespace sdrx {
class MixCarry {
public:
    static constexpr std::size_t maxFrames = 4800; // 100 ms of stereo at the mixer's 48 kHz.
    void clear() { tail_.clear(); }
    std::size_t size() const { return tail_.size(); } // Interleaved samples.

    // out.size() <= size() + bus.size(); all three sizes count complete stereo pairs.
    std::size_t mix(std::span<const float> bus, std::span<float> out, float left, float right) {
        const auto mixAudio = detail::streamKernels().mixAudio;
        const auto old = std::min(tail_.size(), out.size());
        if (old) mixAudio(tail_.data(), out.data(), old/2, left, right);
        const auto fresh = out.size() - old;
        if (fresh) mixAudio(bus.data(), out.data()+old, fresh/2, left, right);
        bus = bus.subspan(fresh);

        // Drop the oldest excess BEFORE growing storage; balanced buses take no detour through tail_.
        const auto remain = tail_.size() - old + bus.size();
        const auto drop = remain - std::min(remain, 2 * maxFrames);
        const auto skipOld = std::min(drop, tail_.size() - old);
        tail_.erase(tail_.begin(), tail_.begin() + old + skipOld);
        bus = bus.subspan(drop - skipOld);
        if (!bus.empty()) tail_.insert(tail_.end(), bus.begin(), bus.end());
        return drop / 2;
    }
private:
    std::vector<float> tail_;
};
} // namespace sdrx
