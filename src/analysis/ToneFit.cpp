// SPDX-License-Identifier: GPL-3.0-or-later
#include "analysis/ToneFit.h"
#include "dsp/Fft.h"
#include "dsp/DspUtil.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <type_traits>

namespace sdrx::measurement {
namespace {
using Complex=std::complex<double>;

// Optimize the continuous windowed periodogram within the selected bin.
// Center the time coordinate to keep the phase derivatives well conditioned.
template<class T>
LineFit project(std::span<const T> x,std::span<const float> w,double scale,double rate,double hz,bool refine) {
    double delta=0;
    const auto binHz=rate/x.size();
    for (int it=0;;++it) {
        Complex a{},b{},c{},v{1,0};
        const auto at=hz+delta*binHz;
        const auto turn=std::polar(1.,-kTwoPi*at/rate);
        for (std::size_t i=0;i<x.size();++i) {
            const auto value=Complex(x[i])*v*double(w[i]);
            a+=value;
            if (refine) {
                const auto t=kTwoPi*((double(i)-.5*(x.size()-1))/x.size());
                b+=Complex(value.imag(),-value.real())*t;
                c-=value*(t*t);
            }
            v*=turn;
        }
        if (!refine || it>=5) return {at,a*scale};
        const auto second=std::norm(b)+(std::conj(a)*c).real();
        if (!(second< -1.e-18)) return {};
        const auto step=-(std::conj(a)*b).real()/second;
        if (std::abs(step)<1.e-9) return {at,a*scale};
        delta=std::clamp(delta+std::clamp(step,-.35,.35),-.8,.8);
    }
}

template<class T>
Intermodulation fitPair(std::span<const T> x,double rate,double a,double b) {
    using State=Intermodulation::State;
    constexpr bool real=std::is_same_v<T,float>;
    const auto n=x.size();
    if (n<128 || n>65536 || !(rate>0 && rate<=1.e9)) return {State::Resolution};
    const auto binHz=rate/n;
    auto valid=[&](double first,double second) {
        if (!(second-first>=8*binHz && 2*first-second>(real ? 0 : -.5*rate)+4*binHz &&
              2*second-first<.5*rate-4*binHz)) return false;
        if (real) {
            // A coincident harmonic, second-order sum or difference cannot
            // be separated from the desired third-order measurement.
            for (auto im:{2*first-second,2*second-first})
                for (auto other:{second-first,first+second,2*first,2*second,3*first,3*second})
                    if (std::abs(im-other)<4*binHz) return false;
        }
        return true;
    };
    if (!valid(a,b)) return {State::Resolution};
    const auto window=makeWindow(n,WindowType::BlackmanHarris);
    const double sum=std::accumulate(window.begin(),window.end(),0.);
    const double scale=(real ? 2. : 1.)/sum;
    Intermodulation r;
    r.first=project(x,window,scale,rate,a,true);
    r.second=project(x,window,scale,rate,b,true);
    a=r.first.hz;b=r.second.hz;
    const auto p=std::norm(r.first.amplitude),q=std::norm(r.second.amplitude);
    if (!(std::min(p,q)>1.e-10 && std::min(p,q)>.005*std::max(p,q))) return {State::Missing};
    if (!valid(a,b)) return {State::Resolution};
    std::vector<T> residual(n);
    Complex s=r.first.amplitude,t=r.second.amplitude;
    const auto stepA=std::polar(1.,kTwoPi*a/rate),stepB=std::polar(1.,kTwoPi*b/rate);
    double energy=0,rest=0;
    for (std::size_t i=0;i<n;++i) {
        if constexpr (real) residual[i]=float(x[i]-(s+t).real());
        else residual[i]=cf32(Complex(x[i])-s-t);
        energy+=window[i]*std::norm(Complex(x[i]));
        rest+=window[i]*std::norm(Complex(residual[i]));
        s*=stepA;t*=stepB;
    }
    if (!(energy>0 && rest<energy*.05)) return {State::Missing};
    r.lower=project(std::span<const T>(residual),window,scale,rate,2*a-b,false);
    r.upper=project(std::span<const T>(residual),window,scale,rate,2*b-a,false);
    r.lowerDbc=r.lower.levelDb()-r.first.levelDb();
    r.upperDbc=r.upper.levelDb()-r.second.levelDb();
    r.imdPercent=100.*std::sqrt((std::norm(r.lower.amplitude)+std::norm(r.upper.amplitude))/(p+q));
    r.state=State::Measured;
    return r;
}
} // namespace

double LineFit::levelDb() const {return powerToDb(std::norm(amplitude));}

Intermodulation twoTones(std::span<const float> x,double rate,double a,double b,bool clipped) {
    if (clipped) return {Intermodulation::State::Clipped};
    return fitPair(x,rate,a,b);
}
Intermodulation twoTones(std::span<const cf32> x,double rate,double a,double b) {
    return fitPair(x,rate,a,b);
}

Carrier carrier(std::span<const cf32> x,double rate,double nominalHz,double spanHz) {
    const auto n=x.size();
    if (n<128 || n>65536 || !std::has_single_bit(n) || !(spanHz>0 && spanHz<=rate && rate<=1.e9) ||
        !(std::abs(nominalHz)<.5*spanHz)) return {};
    const auto window=makeWindow(n,WindowType::Hann);
    const auto sum=std::accumulate(window.begin(),window.end(),0.);
    double power=0,energy=0;
    for (std::size_t i=0;i<n;++i) {
        power+=std::norm(x[i])*window[i];
        energy+=double(window[i])*window[i];
    }
    if (!(power>1.e-14*sum && std::isfinite(power))) return {};
    Carrier r;
    r.tone=project(x,window,1./sum,rate,nominalHz,true);
    r.fraction=std::min(1.,std::norm(r.tone.amplitude)*sum/power);
    const auto margin=.5*spanHz-std::abs(r.tone.hz);
    if (r.fraction<.80 || margin<2*rate/n) return {};
    if (r.fraction<.97 || margin<8*rate/n) return r;

    // For small angles the phase-only SSB density is S_phi(one-sided)/2.
    // Reject deep fades and exclude the four bins nearest the fitted line.
    std::vector<float> phase(n);
    Complex v=std::polar(1.,-std::arg(r.tone.amplitude));
    const auto step=std::polar(1.,-kTwoPi*r.tone.hz/rate);
    for (std::size_t i=0;i<n;++i) {
        const auto point=Complex(x[i])*v;
        if (point.real()<.5*std::abs(r.tone.amplitude)) return r;
        phase[i]=float(std::arg(point)*window[i]);
        v*=step;
    }
    RealFft fft(n);
    std::vector<cf32> bins(n/2+1);
    fft.forward(phase.data(),bins.data());
    const auto limit=std::min(n/2-1,std::size_t(margin*n/rate));
    r.ssb.reserve(limit-3);
    for (std::size_t k=4;k<=limit;++k) r.ssb.push_back(float(powerToDb(std::norm(bins[k])/(rate*energy))));
    return r;
}
} // namespace sdrx::measurement
