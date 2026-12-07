#pragma once
#include "core/SpscRingBuffer.h"
#include <algorithm>

namespace sdrx {
// Consumer-only state; configuration arrives as a snapshot once per callback.
struct MonitorBuffer {
    std::size_t target = 0;
    bool primed = false;
    bool render(SpscRingBuffer<float>& ring, float* out, std::size_t frames,
                unsigned channels, unsigned rate, int latencyMs) {
        const auto count = frames * channels;
        const auto wanted = std::min(ring.capacity()/channels,
            std::max(frames, std::size_t(rate) * std::clamp(latencyMs, 20, 250) / 1000)) * channels;
        if (target != wanted) {
            const auto queued = ring.readAvailable();
            if (wanted < target && queued > wanted) ring.discard(queued - wanted);
            target = wanted;
            primed = false;
        }
        if (!primed && ring.readAvailable() < target) {
            std::fill_n(out, count, 0.f);
            return true; // Intentional priming silence, not a device underrun.
        }
        const auto got = ring.read(out, count);
        primed = got == count;
        std::fill(out+got, out+count, 0.f);
        return primed;
    }
};
} // namespace sdrx
