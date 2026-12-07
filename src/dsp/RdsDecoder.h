#pragma once

#include "dsp/RdsGroups.h"

#include <cstddef>
#include <memory>

namespace sdrx {

using RdsSnapshot = RdsStatus;

// Experimental RDS receiver for the unfiltered, un-deemphasized FM multiplex.
// This is independent of the audio stereo decoder; it also accepts mono FM
// broadcasts carrying RDS. process/reset belong to the DSP thread, while
// snapshot() may be called by the UI or receiver statistics thread.
class RdsDecoder {
public:
    explicit RdsDecoder(double multiplexSampleRate);
    ~RdsDecoder();
    RdsDecoder(const RdsDecoder&) = delete;
    RdsDecoder& operator=(const RdsDecoder&) = delete;

    void process(const float* multiplex, std::size_t count);
    void reset();
    RdsSnapshot snapshot() const;
    bool supported() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sdrx
