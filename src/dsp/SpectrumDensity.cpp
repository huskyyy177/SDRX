// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/SpectrumDensity.h"
#include <algorithm>
#include <cmath>

namespace sdrx {
double DensitySnapshot::quantile(double fraction) const {
    if (!observed) return -200;
    auto target=std::max<std::uint64_t>(1,std::uint64_t(std::ceil(std::clamp(fraction,0.,1.)*observed)));
    for (std::size_t i=0;i<distribution.size();++i) {
        if (target<=distribution[i]) return double(i)-200;
        target-=distribution[i];
    }
    return -200;
}

void SpectrumDensity::observe(const SpectrumFrame& f) {
    using S=DensitySnapshot;
    const auto& bins=f.instantaneousDb();
    const auto n=bins.size();
    if (f.mergedFrames || !f.maxDb.empty() || !n || n!=f.fftSize || f.sampleEnd<=f.sampleStart ||
        f.sampleEnd-f.sampleStart!=n || !(f.enbwHz>0 && f.sampleRate>0 && settings.persistenceSeconds>0)) return;
    const auto step=f.sampleRate/n, startHz=f.centerFrequency-f.sampleRate*.5;
    const auto low=settings.channelHz-.5*settings.widthHz;
    const auto high=low+settings.widthHz;
    if (!(settings.widthHz>=step && low>=startHz && high<=startHz+f.sampleRate)) return;
    const bool reset=!data_.windows || revision_!=f.rfRevision || epoch_!=f.timeEpoch ||
        f.timingUnknown || n!=size_ || f.window!=window_ || f.sampleRate!=data_.rate || f.centerFrequency!=data_.center;
    if (!reset && f.sampleEnd<=data_.end) return;
    const auto from=reset ? f.sampleStart : std::max(data_.end,f.sampleStart);
    const auto weight=f.sampleEnd-from;
    std::array<float,S::columns> column;
    column.fill(-300);
    const auto correction=10*std::log10(f.enbwHz);
    for (std::size_t i=0;i<n;++i) {
        const auto x=i*S::columns/n;
        if (!std::isfinite(bins[i])) return;
        column[x]=std::max(column[x],bins[i]);
    }
    const auto edge=[&](double hz) {
        return std::size_t(std::clamp(std::ceil((hz-startHz)/step),0.,double(n)));
    };
    double peak=-300;
    const auto integral=[&](double left,double right,bool main=false) {
        double sum=0;
        const auto finish=edge(right);
        for (std::size_t i=edge(left);i<finish;++i) {
            if (main) peak=std::max(peak,double(bins[i]));
            sum+=std::exp2(bins[i]*.33219280948873623);
        }
        return 10*std::log10(std::max(1e-20,sum*step/f.enbwHz));
    };
    const auto spacing=settings.adjacentSpacingHz>0 ? settings.adjacentSpacingHz : settings.widthHz;
    const auto adjacent=settings.adjacentWidthHz>0 ? settings.adjacentWidthHz : settings.widthHz;
    const auto belowCenter=settings.channelHz-spacing,aboveCenter=settings.channelHz+spacing;
    const bool valid=spacing>=.5*(adjacent+settings.widthHz) && adjacent>=step;
    const bool lower=valid && belowCenter-adjacent*.5>=startHz;
    const bool upper=valid && aboveCenter+adjacent*.5<=startHz+f.sampleRate;
    const double power=integral(low,high,true);
    const double below=lower ? integral(belowCenter-.5*adjacent,belowCenter+.5*adjacent) : -200;
    const double above=upper ? integral(aboveCenter-.5*adjacent,aboveCenter+.5*adjacent) : -200;

    std::lock_guard lock(mutex_);
    auto& s=data_;
    if (reset) {
        s={};
        s.first=s.end=f.sampleStart;
        revision_=f.rfRevision; epoch_=f.timeEpoch; size_=n;window_=f.window;
        s.center=f.centerFrequency;s.rate=f.sampleRate;s.enbw=f.enbwHz;
    }
    const auto tau=f.sampleRate*settings.persistenceSeconds;
    const auto decay=float(std::exp(-double(f.sampleEnd-s.end)/tau));
    const auto increment=float(-std::expm1(-double(weight)/tau));
    for (auto& v:s.density) v*=decay;
    for (int x=0;x<S::columns;++x) {
        if (column[x]<=-300) continue;
        const auto y=std::clamp(int((S::top-(column[x]-correction))*S::rows/(S::top-S::bottom)),0,S::rows-1);
        s.density[y*S::columns+x]+=increment;
    }
    ++s.windows;
    s.end=f.sampleEnd;
    s.observed+=weight;
    const auto fraction=double(weight)/s.observed;
    auto average=[fraction](double& mean,double db){mean+=fraction*(std::pow(10.,db*.1)-mean);};
    average(s.meanPower,power);
    if (lower) average(s.meanLower,below);
    if (upper) average(s.meanUpper,above);
    s.powerDb=power; s.peakPsd=peak-correction;
    s.lowerDb=below; s.lowerValid=lower;
    s.upperDb=above; s.upperValid=upper;
    s.distribution[std::clamp(int(std::lround(power))+200,0,240)]+=weight;
    if (power>=settings.thresholdDb) s.busy+=weight;
    if (s.peakPsd>settings.maskDbHz) s.aboveMask+=weight;
}
} // namespace sdrx
