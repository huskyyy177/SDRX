#pragma once

#include "dsp/SpectrumEngine.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <utility>

namespace sdrx {

// One producer can submit at IQ/FFT speed while the UI takes one batch per
// event-loop update. Live db/metadata come from the newest frame, but short
// events in any submitted frame survive in maxDb for peak hold/waterfall.
class SpectrumFrameCoalescer {
public:
    // True means this batch needs one queued UI notification. Further pushes
    // return false until take()/reset(), so the UI queue stays bounded.
    bool push(SpectrumFrameLease frame) {
        if (!frame || frame->db.empty()) return false;
        std::lock_guard lock(mutex_);
        const bool notify = !pending_;
        const bool discontinuity = pending_ &&
            (frame->fftSize != pending_->fftSize || frame->sampleRate != pending_->sampleRate
             || frame->centerFrequency != pending_->centerFrequency || frame->db.size() != pending_->db.size()
             || frame->sequence <= pending_->sequence);
        if (pending_ && !discontinuity) {
            // Only peaks cross frame boundaries. The latest traces never move or copy.
            if (frame->maxDb.empty() && !pending_->maxDb.empty()) {
                frame->maxDb.swap(pending_->maxDb);
                merge(frame->maxDb, frame->instantaneousDb());
            } else {
                if (frame->maxDb.empty()) frame->maxDb = frame->instantaneousDb();
                merge(frame->maxDb, pending_->peakInput());
            }
        }
        pending_ = std::move(frame);
        return notify;
    }

    std::shared_ptr<const SpectrumFrame> take() {
        std::lock_guard lock(mutex_);
        return std::shared_ptr<const SpectrumFrame>(std::move(pending_));
    }

    void reset() {
        std::lock_guard lock(mutex_);
        pending_.reset();
    }

private:
    static void merge(std::vector<float>& dst, const std::vector<float>& src) {
        for (std::size_t i = 0; i < dst.size(); ++i)
            if (std::isfinite(src[i]) && (!std::isfinite(dst[i]) || src[i] > dst[i])) dst[i] = src[i];
    }
    std::mutex mutex_;
    SpectrumFrameLease pending_;
};

} // namespace sdrx
