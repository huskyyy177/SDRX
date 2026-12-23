#pragma once

#include "core/TuningLimits.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace sdrx {

// The caller supplies a monotonic clock and resets this policy after tuning.
// No timers or receiver state live here, so timing decisions are deterministic.
class ScanPolicy {
public:
    static constexpr std::int64_t dwellMs = 900;
    static constexpr std::int64_t hangMs = 2700;

    // SSB is dialled at the edge of the passband. Only skip a dwell if
    // every bin covering the wanted side has a valid, low measurement.
    static bool quietPassband(std::span<const float> peaks, double rate, double dialOffset,
                              double width, std::string_view mode, float noiseDb) {
        if (peaks.empty() || !(rate > 0) || !(width > 0) || !std::isfinite(noiseDb)) return false;
        const double shift = ifCenterShift(mode, width);
        const double step = rate / peaks.size();
        const double center = (dialOffset + shift) / step + peaks.size() / 2.;
        const double first = std::floor(center - width / (2 * step));
        const double last = std::ceil(center + width / (2 * step));
        if (!(first >= 0 && last < peaks.size())) return false;
        for (auto i = static_cast<std::size_t>(first); i <= static_cast<std::size_t>(last); ++i)
            if (!std::isfinite(peaks[i]) || peaks[i] >= noiseDb + 9) return false;
        return true;
    }

    void reset(std::int64_t nowMs) {
        tunedAt_ = nowMs;
        flushed_ = false;
        previousOpen_.reset();
        lastFresh_.reset();
        firstSignalAt_.reset();
        lastSignalAt_.reset();
    }

    enum class Decision { Waiting, Holding, Advance, Unresolved };

    // A sample from the previous tuning can arrive even after a network
    // command returns. Discard the first fresh observation and require two
    // distinct, agreeing measurements before deciding at the dwell boundary.
    Decision observe(std::int64_t now, bool pending, bool fresh, bool open,
                     std::int64_t maximumHold, std::int64_t dwell, std::int64_t hang) {
        if (!tunedAt_) reset(now);
        if (pending) {
            flushed_=false;
            previousOpen_.reset();
        }
        if (holding()) {
            if (elapsed(now,*firstSignalAt_)>=maximumHold) return Decision::Advance;
            if (pending || !fresh)
                return elapsed(now,*lastFresh_)>=std::max<std::int64_t>(dwell,100)
                    ? Decision::Unresolved : Decision::Waiting;
            lastFresh_=now;
            return shouldAdvance(now,open,maximumHold,dwell,hang) ? Decision::Advance : Decision::Holding;
        }
        const bool due=elapsed(now,*tunedAt_)>=dwell;
        bool confirmed=false;
        if (!pending && fresh) {
            if (flushed_) {
                confirmed=previousOpen_ && *previousOpen_==open && lastFresh_ &&
                    elapsed(now,*lastFresh_)<=std::clamp<std::int64_t>(dwell/2,40,200);
                previousOpen_=open;
            }
            flushed_=true;
            lastFresh_=now;
        }
        if (!due) return Decision::Waiting;
        if (!confirmed) return Decision::Unresolved;
        return shouldAdvance(now,open,maximumHold,dwell,hang) ? Decision::Advance : Decision::Holding;
    }

    bool shouldAdvance(std::int64_t nowMs, bool squelchOpen,
                       std::int64_t maximumHoldMs = 10000,
                       std::int64_t dwell = dwellMs, std::int64_t hang = hangMs) {
        if (!tunedAt_) {
            reset(nowMs);
            return false;
        }
        // Allow tuning, filtering and the receiver's signal meter to settle.
        // In particular, do not retain the previous channel's open squelch.
        if (elapsed(nowMs, *tunedAt_) < dwell) return false;

        if (squelchOpen) {
            if (!firstSignalAt_) firstSignalAt_ = nowMs;
            lastSignalAt_ = nowMs;
        }
        if (!firstSignalAt_) return true;

        // The cap includes the hang time and spans intermittent signals too.
        // A low squelch threshold must never stop the scan indefinitely.
        if (elapsed(nowMs, *firstSignalAt_) >= std::max<std::int64_t>(0, maximumHoldMs))
            return true;
        return !squelchOpen && elapsed(nowMs, *lastSignalAt_) >= hang;
    }

    bool holding() const { return firstSignalAt_.has_value(); }

private:
    static std::int64_t elapsed(std::int64_t nowMs, std::int64_t sinceMs) {
        return std::max<std::int64_t>(0, nowMs - sinceMs);
    }

    bool flushed_ = false;
    std::optional<bool> previousOpen_;
    std::optional<std::int64_t> lastFresh_;
    std::optional<std::int64_t> tunedAt_;
    std::optional<std::int64_t> firstSignalAt_;
    std::optional<std::int64_t> lastSignalAt_;
};

} // namespace sdrx
