#pragma once
#include "core/Types.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

namespace sdrx {
struct PrefixTiming { int useful, prefix; double correlation; };
// Look for a repeated cyclic prefix at the same phase in several consecutive
// symbols. A continuous tone correlates at every phase and fails the contrast check.
inline std::optional<PrefixTiming> measureCyclicPrefix(std::span<const cf32> x) {
    std::optional<PrefixTiming> best;
    double bestScore = .45;
    if (x.size()<128 || x.size()>8192) return {};
    struct Bin { std::complex<double> cross{}; double power=0; };
    for (int lag=16; lag<=std::min<int>(512,int(x.size()/5)); ++lag) {
        for (int divisor : {4,8,16,32}) {
            if (lag%divisor || lag/divisor<4) continue;
            const int cp=lag/divisor, period=lag+cp;
            const int repeats=(int(x.size())-lag)/period;
            if (repeats<4) continue;
            std::vector<Bin> bins(period);
            Bin total;
            for (int i=0;i<repeats*period;++i) {
                const auto a=x[i], b=x[i+lag];
                auto& phase=bins[i%period]; phase.cross+=std::complex<double>(std::conj(a)*b);
                phase.power+=.5*(std::norm(a)+std::norm(b));
            }
            for (const auto& bin:bins) { total.cross+=bin.cross; total.power+=bin.power; }
            if (!(total.power>1e-12)) continue;
            Bin window;
            for (int i=0;i<cp;++i) { window.cross+=bins[i].cross; window.power+=bins[i].power; }
            for (int p=0;p<period;++p) {
                const double inside=std::abs(window.cross)/std::max(window.power,1e-12);
                const double outside=std::abs(total.cross-window.cross)/std::max(total.power-window.power,1e-12);
                const double score=inside-outside;
                if (inside>.64 && score>bestScore && window.power>total.power*cp/period*.25) {
                    bestScore=score; best=PrefixTiming{lag,cp,inside};
                }
                const auto& add=bins[(p+cp)%period]; const auto& remove=bins[p];
                window.cross+=add.cross-remove.cross; window.power+=add.power-remove.power;
            }
        }
    }
    return best;
}
// Phase transitions in oversampled BPSK/QPSK (including direct sequence signals)
// carry a clock even when adjacent chips have the same phase. Require regularly
// spaced edges, single-chip intervals and consistent timing across the entire capture.
inline std::optional<double> measurePhaseClock(std::span<const cf32> iq, double rate) {
    if (iq.size() < 256 || iq.size() > 8192 || !(rate > 0)) return {};
    std::vector<double> magnitude(iq.size());
    std::transform(iq.begin(), iq.end(), magnitude.begin(), [](cf32 v){ return std::abs(v); });
    auto middle = magnitude.begin() + magnitude.size()/2;
    std::nth_element(magnitude.begin(), middle, magnitude.end());
    const double floor = *middle * .3;
    if (!(floor > 1e-6)) return {};
    std::vector<cf32> steps(iq.size());
    cf32 mean{};
    for (size_t i = 1; i < iq.size(); ++i) {
        const auto change = iq[i] * std::conj(iq[i-1]);
        if (std::min(std::abs(iq[i]), std::abs(iq[i-1])) <= floor) continue;
        steps[i] = change / std::abs(change);
        mean += steps[i];
    }
    if (std::abs(mean) < .55 * iq.size()) return {};
    const auto carrier = mean / std::abs(mean);
    std::vector<int> edges;
    for (int i = 1; i < int(steps.size()); ++i) {
        if (std::norm(steps[i]) < .5 || (steps[i] * std::conj(carrier)).real() > .45) continue;
        if (!edges.empty() && i - edges.back() == 1) continue;
        edges.push_back(i);
    }
    if (edges.size() < 24) return {};
    std::vector<int> gaps;
    for (size_t i = 1; i < edges.size(); ++i) gaps.push_back(edges[i] - edges[i-1]);
    auto lower = gaps.begin() + gaps.size()/4;
    std::nth_element(gaps.begin(), lower, gaps.end());
    // Quantized edge positions can border two adjacent integer sample intervals.
    for (int initial = *lower + 1; initial >= std::max(3,*lower - 1); --initial) {
        double period = initial;
        for (int iteration = 0; iteration < 3; ++iteration) {
            double cross = 0, energy = 0;
            for (const int gap : gaps) {
                const int chips = std::max(1,int(std::round(gap / period)));
                cross += double(chips)*gap; energy += double(chips)*chips;
            }
            period = cross/energy;
        }
        if (period < 2.8) continue;
        // Fit absolute edge time against elapsed chip count to preserve fractional rates.
        double sx=0, sy=0, sxx=0, sxy=0;
        std::vector<int> ticks(edges.size());
        int singles=0;
        for (size_t i=1; i<edges.size(); ++i) {
            const int jump=std::max(1,int(std::round((edges[i]-edges[i-1])/period)));
            ticks[i]=ticks[i-1]+jump;
            singles+=jump==1;
            const double x=ticks[i], y=edges[i]-edges.front();
            sx+=x; sy+=y; sxx+=x*x; sxy+=x*y;
        }
        if (singles < int(edges.size()/5)) continue;
        const double n=double(edges.size());
        const double fitted=(sxy-sx*sy/n)/(sxx-sx*sx/n);
        const double phase=(sy-fitted*sx)/n;
        size_t aligned=0;
        for (size_t i=0; i<edges.size(); ++i)
            aligned+=std::abs(edges[i]-edges.front()-phase-fitted*ticks[i]) <= std::min(.16*fitted,.85);
        if (fitted>=2.8 && aligned >= .95*n) return rate/fitted;
    }
    return {};
}
// Require four repeatable envelope edges and a clear off interval.
inline std::optional<double> measureBurstPeriod(std::span<const cf32> x,double rate) {
    if (!(rate>0) || x.size()<128) return {};
    std::vector<double> power;
    for (std::size_t i=0;i+8<=x.size();i+=8) {
        double sum=0; for (std::size_t j=0;j<8;++j) sum+=std::norm(x[i+j]);
        power.push_back(sum/8);
    }
    auto sorted=power; std::sort(sorted.begin(),sorted.end());
    const double lo=sorted[sorted.size()/5], hi=sorted[sorted.size()*9/10];
    if (!(hi>std::max(1e-10,lo*8))) return {};
    std::vector<int> edges; bool on=power.front()>lo+.4*(hi-lo);
    for (int i=1;i<int(power.size());++i) {
        if (!on && power[i]>lo+.65*(hi-lo)) { on=true; edges.push_back(i); }
        if (on && power[i]<lo+.2*(hi-lo)) on=false;
    }
    if (edges.size()<4) return {};
    const double period=double(edges.back()-edges.front())/(edges.size()-1);
    for (std::size_t i=1;i<edges.size();++i) if (std::abs(edges[i]-edges[i-1]-period)>std::max(1.,.08*period)) return {};
    return period*8/rate;
}
}
