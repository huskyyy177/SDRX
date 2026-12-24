#pragma once
#include <cstddef>
#include <span>

namespace sdrx {

// Optional producer-owned stereo workspaces. Empty spans cost no copies.
// Every requested output must describe the same 48 kHz sample interval.
struct AudioTaps {
    std::span<float> demodulated, filtered, gain;
    std::size_t samples = 0;
    bool valid = false, transitioning = false;
    int latency = 0;

    bool fits(std::size_t count) const {
        return (demodulated.empty() || count <= demodulated.size()) &&
               (filtered.empty() || count <= filtered.size()) &&
               (gain.empty() || count <= gain.size());
    }
};

} // namespace sdrx
