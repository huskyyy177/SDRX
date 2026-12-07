#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sdrx {
struct PowerReference {
    std::string profile;
    int gainCentiDb{};
    long long frequencyHz{};
    double offsetDb{};
};
class PowerCalibration {
public:
    const std::vector<PowerReference>& references() const { return points_; }
    bool record(PowerReference p) {
        if (p.profile.empty() || p.profile.size() > 4096 || p.frequencyHz <= 0 || p.frequencyHz > 10000000000LL ||
            p.gainCentiDb < -30000 || p.gainCentiDb > 30000 || !std::isfinite(p.offsetDb) || std::abs(p.offsetDb) > 200) return false;
        for (auto& old : points_) {
            if (old.profile == p.profile && old.gainCentiDb == p.gainCentiDb && old.frequencyHz == p.frequencyHz) {
                old.offsetDb = p.offsetDb;
                return true;
            }
        }
        if (points_.size() >= 1024) return false;
        points_.push_back(std::move(p));
        return true;
    }
    void forget(const std::string& profile) {
        std::erase_if(points_, [&](const auto& p) { return p.profile == profile; });
    }
    std::optional<double> offset(const std::string& profile, int gain, long long hz) const {
        struct Bracket { const PowerReference* low{}; const PowerReference* high{}; };
        std::map<int, Bracket> rows;
        for (const auto& p : points_) {
            if (p.profile != profile) continue;
            auto& row = rows[p.gainCentiDb];
            if (p.frequencyHz <= hz && (!row.low || p.frequencyHz > row.low->frequencyHz)) row.low = &p;
            if (p.frequencyHz >= hz && (!row.high || p.frequencyHz < row.high->frequencyHz)) row.high = &p;
        }
        std::optional<std::pair<int,double>> lower;
        for (const auto& [g, row] : rows) {
            if (!row.low || !row.high) continue;
            const auto span = row.high->frequencyHz - row.low->frequencyHz;
            const double offset = span ? std::lerp(row.low->offsetDb, row.high->offsetDb, double(hz-row.low->frequencyHz)/span) : row.low->offsetDb;
            if (g == gain) return offset;
            if (g < gain) lower = {g,offset};
            else if (lower) return std::lerp(lower->second, offset, double(gain-lower->first)/(g-lower->first));
        }
        return {};
    }
private:
    std::vector<PowerReference> points_;
};
} // namespace sdrx
