#pragma once

#include "dsp/SpectrumEngine.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <optional>

namespace sdrx {

inline constexpr int kWaterfallRows = 1024;

struct WaterfallRow {
    PeakWindow window;
    double rate=0;
    std::uint64_t epoch=0, revision=0, merged=0;
    bool repeated=false, gap=false, unknown=false;
    static WaterfallRow from(const SpectrumFrame& f) {
        return {f.peakWindow(),f.sampleRate,f.timeEpoch,f.rfRevision,f.mergedFrames,false,f.gapBefore,f.timingUnknown};
    }
    bool valid() const { return window.valid() && rate>0 && std::isfinite(rate); }
    bool sameClock(const WaterfallRow& other) const {
        return epoch==other.epoch && revision==other.revision && rate==other.rate;
    }
    double secondsFrom(const WaterfallRow& older) const {
        // Subtract sample indices before converting to double, including for
        // captures whose absolute position is above 2^53.
        if (!valid() || !older.valid() || !sameClock(older))
            return std::numeric_limits<double>::quiet_NaN();
        auto diff=[](std::uint64_t a,std::uint64_t b){return a>=b ? double(a-b) : -double(b-a);};
        return (diff(window.start,older.window.start)+diff(window.end,older.window.end))/(2.*rate);
    }
};

struct WaterfallWrite {
    WaterfallRow row;
    int count=0;
};

// Called once, on the renderer, after trimming pending frames. The same write
// controls both the texture upload and the metadata sent to the GUI.
class WaterfallCadence {
public:
    void reset() { next_=NAN; pending_.reset(); }
    WaterfallWrite add(const SpectrumFrame& frame,double time,double rowsPerSecond) {
        auto current=WaterfallRow::from(frame);
        if (!std::isfinite(next_)) next_=time;
        if (pending_ && current.sameClock(*pending_)) {
            if (pending_->window.power>current.window.power) current.window=pending_->window;
            current.merged+=pending_->merged+1;
            current.gap|=pending_->gap;
            current.unknown|=pending_->unknown;
        }
        constexpr double epsilon=1.e-9;
        if (rowsPerSecond>0 && time+epsilon<next_) {
            pending_=current;
            return {};
        }
        pending_.reset();
        if (rowsPerSecond<=0) return {current,1};
        const double rows=std::floor((time-next_+epsilon)*rowsPerSecond)+1;
        next_+=rows/rowsPerSecond;
        return {current,static_cast<int>(std::clamp(rows,1.,double(kWaterfallRows)))};
    }
private:
    double next_=NAN;
    std::optional<WaterfallRow> pending_;
};

class WaterfallHistory {
public:
    void clear() { rows_.clear(); }
    void append(WaterfallWrite write) {
        for (int i=0;i<write.count;++i) {
            // The top row represents this observation. Padding below it has
            // the very same timestamp and cannot imply additional samples.
            write.row.repeated=i+1<write.count;
            rows_.push_front(write.row);
            if (rows_.size()>kWaterfallRows) rows_.pop_back();
        }
    }
    WaterfallRow at(double y) const {
        if (!(y>=0 && y<=1)) return {};
        // Matches floor(vUv.y * rows) in panadapter.frag.
        const auto index=std::min(int(y*kWaterfallRows),kWaterfallRows-1);
        return index<int(rows_.size()) ? rows_[index] : WaterfallRow{};
    }
    double delta(double a,double b) const { return std::abs(at(a).secondsFrom(at(b))); }
private:
    std::deque<WaterfallRow> rows_;
};
} // namespace sdrx
