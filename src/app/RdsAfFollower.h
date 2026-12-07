#pragma once
#include "dsp/RdsGroups.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace sdrx {
// All inputs refer to VFO A. A candidate must recover the original PI and
// improve the measured power before replacing the listener's station.
class RdsAfFollower {
public:
    std::optional<double> update(std::int64_t now, double hz, const RdsStatus& rds, double db) {
        if (trial_) {
            if (hz != candidate_) { *this = {}; return {}; }
            if (rds.tunedHz == hz && rds.synced && rds.goodGroups >= 3 && rds.pi == pi_ && db >= weakDb_ + 3) {
                *this = {}; cooldown_ = now + 30000; return {};
            }
            if (now < trialUntil_ && !(rds.tunedHz == hz && rds.synced && rds.goodGroups >= 3 && rds.pi != pi_)) return {};
            trial_ = false; weakSince_.reset(); cooldown_ = now + 30000;
            return origin_;
        }
        if (origin_ != hz) {
            const auto cooldown = cooldown_; *this = {}; origin_ = hz; cooldown_ = cooldown;
        }
        if (rds.tunedHz != hz || !std::isfinite(db)) return {};
        if (rds.synced && rds.pi && rds.goodGroups >= 3) {
            if (pi_ != rds.pi) { pi_ = rds.pi; alternatives_.clear(); next_ = 0; bestDb_ = db; }
            if (!rds.afKhz.empty()) alternatives_ = rds.afKhz;
            bestDb_ = std::max(db, bestDb_ - .04);
        }
        if (alternatives_.empty() || now < cooldown_ || db > bestDb_ - 8) { weakSince_.reset(); return {}; }
        if (!weakSince_) weakSince_ = now;
        if (now - *weakSince_ < 2000) return {};
        for (std::size_t n = 0; n < alternatives_.size(); ++n) {
            candidate_ = 1000. * alternatives_[next_++ % alternatives_.size()];
            if (candidate_ == hz || candidate_ < 87500000 || candidate_ > 108000000) continue;
            weakDb_ = db; trialUntil_ = now + 6000; trial_ = true;
            return candidate_;
        }
        return {};
    }
    std::optional<double> cancel(double hz) {
        const std::optional<double> original = trial_ && hz == candidate_ ? std::optional(origin_) : std::nullopt;
        *this = {}; return original;
    }
    bool probing() const { return trial_; }
private:
    std::vector<unsigned> alternatives_;
    std::size_t next_ = 0;
    std::uint16_t pi_ = 0;
    double origin_ = 0, candidate_ = 0, bestDb_ = -200, weakDb_ = -200;
    std::int64_t trialUntil_ = 0, cooldown_ = 0;
    std::optional<std::int64_t> weakSince_;
    bool trial_ = false;
};
}
