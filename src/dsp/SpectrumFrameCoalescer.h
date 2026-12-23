#pragma once

#include "dsp/SpectrumEngine.h"
#include "dsp/StreamKernels.h"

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
            (frame->resetPeaks || frame->rfRevision!=pending_->rfRevision || frame->timeEpoch!=pending_->timeEpoch || frame->fftSize != pending_->fftSize || frame->sampleRate != pending_->sampleRate
             || frame->centerFrequency != pending_->centerFrequency || frame->db.size() != pending_->db.size()
             || frame->sequence <= pending_->sequence);
        if (pending_ && !discontinuity) {
            // A reset belongs to the whole batch even if the frame carrying
            // it is replaced again before the UI drains the queue.
            frame->resetPeaks = pending_->resetPeaks;
            frame->retainOlderTiming(*pending_);
            // The old frame is exclusively owned here. Donate its strongest
            // trace on the first merge, avoiding a full-size allocation/copy.
            if (frame->maxDb.empty()) {
                auto& previous = !pending_->maxDb.empty() ? pending_->maxDb
                               : !pending_->rawDb.empty() ? pending_->rawDb : pending_->db;
                frame->maxDb.swap(previous);
                merge(frame->maxDb, frame->instantaneousDb());
            } else {
                merge(frame->maxDb, pending_->peakInput());
            }
        } else if (discontinuity) frame->resetPeaks = true;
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
        detail::streamKernels().mergePeaks(dst.data(), src.data(), dst.size());
    }
    std::mutex mutex_;
    SpectrumFrameLease pending_;
};

} // namespace sdrx
