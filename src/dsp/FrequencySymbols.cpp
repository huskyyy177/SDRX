// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/VectorAnalyzer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace sdrx {
namespace {
struct Fit {
    double offset=0,step=0,cost=1.e12,timing=0;
    std::vector<unsigned> decisions;
    std::vector<double> measured;
};

// For GMSK the filtered pulse at a symbol center depends on neighbouring
// bits. Compare against the Gaussian response to the tentative sequence,
// and leave its prediction error in the reported discriminator samples.
Fit slice(std::span<const double> freq,double offset,double period,const Constellation& table,
          double gaussianBt,double baud) {
    const bool gaussian=table.mode==VectorMode::Gmsk;
    Fit fit;
    fit.timing=offset;
    const int count=int(freq.size()/period)-5;
    std::vector<double> raw(count),model(count);
    const auto sample=[&](double t) {
        const int j=int(t);
        return std::lerp(freq[j],freq[j+1],t-j);
    };
    for (int i=0;i<count;++i) {
        const auto t=offset+i*period;
        // Average the interior of each rectangular FSK symbol. For GMSK use
        // the pulse center, where the contribution of this bit is maximal.
        raw[i]=gaussian ? sample(t) : (sample(t-.20*period)+sample(t)+sample(t+.20*period))/3.;
    }
    std::array<double,5> pulse{0,0,1,0,0};
    if (gaussian) {
        const double alpha=std::sqrt(2.)*kPi*gaussianBt/std::sqrt(std::log(2.));
        for (int k=-2;k<=2;++k)
            pulse[k+2]=.5*(std::erf(alpha*(.5-k))-std::erf(alpha*(-.5-k)));
    }
    fit.offset=std::accumulate(raw.begin(),raw.end(),0.)/count;
    fit.step=gaussian ? baud*.25 : std::sqrt(std::max(0.,
        std::inner_product(raw.begin(),raw.end(),raw.begin(),0.)/count-fit.offset*fit.offset));
    fit.decisions.resize(count);
    for (int pass=0;pass<5;++pass) {
        if (!(fit.step>1.e-7)) return fit;
        for (int i=0;i<count;++i) fit.decisions[i]=table.nearest((raw[i]-fit.offset)/fit.step);
        double xx=0,xy=0,sx=0,sy=0;
        for (int i=2;i<count-2;++i) {
            double d=0;
            for (int k=-2;k<=2;++k) d+=pulse[k+2]*table.points[fit.decisions[i+k]].real();
            model[i]=d;
            xx+=d*d;xy+=d*raw[i];sx+=d;sy+=raw[i];
        }
        const auto n=count-4;
        if (!(n*xx-sx*sx>1.e-6)) return fit;
        fit.step=(n*xy-sx*sy)/(n*xx-sx*sx);
        fit.offset=(sy-fit.step*sx)/n;
    }
    if (!(fit.step>0) || (gaussian && std::abs(fit.step/baud-.25)>.025)) return fit;
    fit.measured.resize(count);
    double error=0,energy=0;
    for (int i=2;i<count-2;++i) {
        const double d=table.points[fit.decisions[i]].real();
        const auto residual=(raw[i]-fit.offset)/fit.step-model[i];
        fit.measured[i]=d+residual;
        error+=residual*residual;
        energy+=d*d;
    }
    fit.cost=error/energy;
    return fit;
}
} // namespace

void recoverFrequencySymbols(std::span<const cf32> x,const VectorSettings& settings,VectorResult& out) {
    using State=VectorResult::State;
    out.state=State::Unlocked;
    const Constellation table(settings.mode);
    const double period=out.sampleRate/out.baud;
    if (period<4) {out.state=State::Insufficient;return;}
    std::vector<double> freq(x.size());
    for (std::size_t i=1;i<x.size();++i)
        freq[i]=std::arg(std::complex<double>(x[i])*std::conj(std::complex<double>(x[i-1])))*out.sampleRate/kTwoPi;
    Fit best;
    for (int tick=0;tick<32;++tick) {
        auto trial=slice(freq,(2.+tick/32.)*period,period,table,settings.gaussianBt,out.baud);
        if (trial.cost<best.cost) best=std::move(trial);
    }
    if (!(best.cost<(table.order==4 ? .018 : .05))) return;
    std::array<int,4> used{};
    const auto count=best.measured.size()-4;
    for (std::size_t i=2;i<count+2;++i) ++used[best.decisions[i]];
    for (unsigned i=0;i<table.order;++i) if (used[i]<.04*count || used[i]>.90*count) return;
    const auto outer=best.step*table.points.back().real();
    if (std::abs(best.offset)+outer>=out.sampleRate*.49) return;
    out.mode=settings.mode;
    out.offsetHz=best.offset;
    out.deviationHz=outer;
    out.state=State::Locked;
    out.timing=best.timing/period-2;
    out.constellation=table.points;
    double reference=0;
    for (std::size_t i=2;i<count+2;++i) reference+=std::norm(table.points[best.decisions[i]]);
    const double rms=std::sqrt(reference/count);
    out.frequencyErrorHz=std::sqrt(best.cost)*rms*best.step;
    for (std::size_t i=2;i<count+2;++i) {
        const auto idx=best.decisions[i];
        const auto code=table.gray(idx);
        const auto t=best.timing+i*period;
        SymbolPoint point{{float(best.measured[i]),0},table.points[idx],code};
        point.sample=out.begin+t-.5; // discriminator straddles two adjacent input samples
        point.frequencyErrorHz=(best.measured[i]-point.ideal.real())*best.step;
        out.symbols.push_back(point);
        for (unsigned b=table.width;b>0;--b) out.bits.push_back((code>>(b-1))&1 ? '1' : '0');
        if (out.eye.size()<65*64) for (int p=-32;p<=32;++p) {
            const auto pos=t+p*period/32.;
            const auto j=std::size_t(pos);
            out.eye.emplace_back(float((std::lerp(freq[j],freq[j+1],pos-j)-best.offset)/best.step),0.f);
        }
    }
}
} // namespace sdrx
