#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

namespace sdrx {

// The caller supplies a monotonic clock and resets this policy after tuning.
// No timers or receiver state live here, so timing decisions are deterministic.
class ScanPolicy {
public:
    static constexpr std::int64_t dwellMs = 900;
    static constexpr std::int64_t hangMs = 2700;

    void reset(std::int64_t nowMs) {
        tunedAt_ = nowMs;
        firstSignalAt_.reset();
        lastSignalAt_.reset();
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

    std::optional<std::int64_t> tunedAt_;
    std::optional<std::int64_t> firstSignalAt_;
    std::optional<std::int64_t> lastSignalAt_;
};

} // namespace sdrx
