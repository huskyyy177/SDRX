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
    std::string referenceSource,environment;
    long long measuredUtc=0,expiresUtc=0,samples=0;
    double lossDb=0,uncertaintyDb=-1,meanPower=0,variance=0,sampleRate=0;
    int referenceChannel=-1;
    bool validAt(long long utc) const {
        return !utc || ((!measuredUtc || measuredUtc<=utc) && (!expiresUtc || utc<expiresUtc));
    }
};
class PowerCalibration {
public:
    const std::vector<PowerReference>& references() const { return points_; }
    bool record(PowerReference p) {
        if (p.profile.empty() || p.profile.size() > 4096 || p.frequencyHz <= 0 || p.frequencyHz > 10000000000LL ||
            p.gainCentiDb < -30000 || p.gainCentiDb > 30000 || !std::isfinite(p.offsetDb) || std::abs(p.offsetDb) > 200) return false;
        if (p.referenceSource.size()>512 || p.environment.size()>1024 ||
            p.measuredUtc<0 || p.expiresUtc<0 || (p.expiresUtc && p.expiresUtc<=p.measuredUtc) ||
            p.referenceChannel< -1 || p.referenceChannel>255 || p.samples<0 ||
            !(p.lossDb>=0 && p.lossDb<=150) ||
            !(p.uncertaintyDb==-1 || (p.uncertaintyDb>=0 && p.uncertaintyDb<=100)) ||
            !(p.meanPower>=0 && p.meanPower<=2) || !(p.variance>=0 && p.variance<=4) ||
            !(p.sampleRate>=0 && p.sampleRate<=1e8)) return false;
        for (auto& old : points_) {
            if (old.profile == p.profile && old.gainCentiDb == p.gainCentiDb && old.frequencyHz == p.frequencyHz) {
                old = std::move(p);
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
    std::optional<double> offset(const std::string& profile, int gain, long long hz,long long now=0) const {
        struct Bracket { const PowerReference* low{}; const PowerReference* high{}; };
        std::map<int, Bracket> rows;
        for (const auto& p : points_) {
            if (p.profile != profile || !p.validAt(now)) continue;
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
