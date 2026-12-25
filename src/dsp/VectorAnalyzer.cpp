// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/VectorAnalyzer.h"
#include "dsp/DspUtil.h"
#include "dsp/Fft.h"
#include "dsp/ModulationTiming.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>

namespace sdrx {
namespace {
using Complex=std::complex<double>;
using Mode=VectorMode;
constexpr double deg=180/kPi;

Complex moment(Complex z,unsigned m) {
    const auto power=std::norm(z);
    if (power<1e-20) return {};
    auto u=z*z/power;
    if (m>=4) u*=u;
    if (m==8) u*=u;
    if (m==12) u=u*u*u;
    return u*std::min(4.,power);
}

// A Hann-windowed, zero-padded periodogram. Interpolation refines the
// position of a detected line, it does not increase the time resolution.
struct Lines {
    const std::size_t length;
    Fft fft;
    std::vector<float> window;
    explicit Lines(std::size_t n):length(n),fft(2*std::bit_ceil(n)),window(makeWindow(n,WindowType::Hann)) {}
    template<class Sample> double strongest(Sample at, bool clock=false) {
        auto* in=fft.input();
        const int n=int(fft.size());
        for (std::size_t i=0;i<length;++i) in[i]=cf32(Complex(at(i)))*window[i];
        std::fill(in+length,in+n,cf32{});
        const auto* out=fft.executePrepared();
        auto power=[&](int i){return std::norm(Complex(out[(i+n)%n]));};
        const int first=clock ? int(std::ceil(48.*n/length)) : 0;
        const int limit=clock ? n/2 : n;
        int peak=first;
        for (int i=first+1;i<limit;++i) if (power(i)>power(peak)) peak=i;
        if (clock) {
            if (power(peak)<std::max(1e-18,power(0)*.0025)) return 0;
            const auto maximum=power(peak);
            // Short rectangular edges contain many harmonics of the clock.
            for (int div=std::min(32,peak/first);div>=2;--div) {
                const int sub=int(std::round(double(peak)/div));
                if (sub>=first && power(sub)>.45*maximum && power(sub)>=power(sub-1) && power(sub)>=power(sub+1)) {
                    peak=sub;
                    break;
                }
            }
        }
        auto db=[&](int i){return std::log(std::max(1e-30,power(i)));};
        const auto curve=db(peak-1)+db(peak+1)-2*db(peak);
        const auto delta=curve< -1e-12 ? std::clamp(.5*(db(peak-1)-db(peak+1))/curve,-.5,.5) : 0.;
        return ((peak>=n/2 ? peak-n : peak)+delta)/n;
    }
};

double clockRate(std::span<const cf32> x,Lines& spectral,Complex step) {
    if (auto exact=measurePhaseClock(x.first(std::min<std::size_t>(8192,x.size())),1.)) return *exact;
    const auto carrier=std::polar(1.,std::arg(step));
    const auto edge=spectral.strongest([&](std::size_t i){
        return i ? std::norm(Complex(x[i])-carrier*Complex(x[i-1])) : 0.;
    },true);
    if (edge>0) return edge;
    return spectral.strongest([&](std::size_t i){return double(std::norm(x[i]));},true);
}

// Cubic interpolator at a fractional sample position. Callers retain a guard
// interval at both ends of the contiguous observation.
Complex interpolate(std::span<const cf32> x,double t) {
    const auto i=std::size_t(t);
    const auto u=t-i;
    const Complex a=x[i-1],b=x[i],c=x[i+1],d=x[i+2];
    return b+.5*u*((c-a)+u*((2.*a-5.*b+4.*c-d)+u*(-a+3.*b-3.*c+d)));
}

struct Fit {
    Complex gain{};
    double cost=1e9;
};
Fit align(std::span<const Complex> samples,const Constellation& table) {
    Complex phasor{};
    double total=0;
    for (auto z:samples) { phasor+=moment(z,table.symmetry); total+=std::norm(z); }
    if (total<1e-10 || std::abs(phasor)<1e-9) return {};
    Complex gain=std::polar(std::sqrt(samples.size()/total),table.rotation-std::arg(phasor)/table.symmetry);
    // The 12th power resolves the outer ring only modulo 30 degrees.
    // Use the inner ring to select one of the three inequivalent axes.
    if (table.mode==Mode::Apsk16) {
        double best=1.e50;
        Complex chosen=gain;
        for (int i=-1;i<=1;++i) {
            const auto trial=gain*std::polar(1.,kPi*i/6);
            double cost=0;
            for (auto z:samples) cost+=std::norm(z*trial-Complex(table.points[table.nearest(z*trial)]));
            if (cost<best) {best=cost;chosen=trial;}
        }
        gain=chosen;
    }
    // Least squares gain and phase using hard slicer decisions.
    for (int pass=0;pass<(table.order>=256 ? 5 : 2);++pass) {
        Complex cross{};
        double ref=0;
        for (auto z:samples) {
            const Complex ideal=table.points[table.nearest(z*gain)];
            cross+=ideal*std::conj(z);
            ref+=std::norm(ideal);
        }
        if (std::abs(cross)<1e-12) return {};
        gain=ref/std::conj(cross);
    }
    double errors=0,ref=0;
    for (auto z:samples) {
        const Complex d=table.points[table.nearest(z*gain)];
        ref+=std::norm(d);
        errors+=std::norm(z*gain-d);
    }
    return {gain,errors/ref};
}

// Initialize on the first half. Tikhonov regularization with an identity
// prior prevents a nearly singular or repetitive input from exploding.
bool equalize(std::vector<Complex>& data,const Constellation& c,std::size_t split) {
    constexpr int taps=5;
    std::array<std::array<Complex,taps+1>,taps> a{};
    for (std::size_t i=2;i+2<split;++i) {
        const Complex d=c.points[c.nearest(data[i])];
        for (int u=0;u<taps;++u) {
            const auto x=std::conj(data[i-2+u]);
            for (int v=0;v<taps;++v) a[u][v]+=x*data[i-2+v];
            a[u][taps]+=x*d;
        }
    }
    for (int u=0;u<taps;++u) a[u][u]+=split*.001;
    a[2][taps]+=split*.001;
    for (int p=0;p<taps;++p) {
        int pivot=p;
        for (int i=p+1;i<taps;++i) if (std::abs(a[i][p])>std::abs(a[pivot][p])) pivot=i;
        std::swap(a[p],a[pivot]);
        const auto diag=a[p][p];
        if (std::abs(diag)<1e-10) return false;
        for (int j=p;j<=taps;++j) a[p][j]/=diag;
        for (int i=0;i<taps;++i) if (i!=p) {
            const auto x=a[i][p];
            for (int j=p;j<=taps;++j) a[i][j]-=x*a[p][j];
        }
    }
    const auto raw=data;
    for (std::size_t i=split+2;i+2<raw.size();++i) {
        data[i]={};
        double energy=.01;
        for (int j=0;j<taps;++j) {
            data[i]+=raw[i-2+j]*a[j][taps];
            energy+=std::norm(raw[i-2+j]);
        }
        // A prediction is scored before its decision can change the taps.
        // Gate outliers to avoid training the NLMS loop on a cycle slip.
        const auto error=Complex(c.points[c.nearest(data[i])])-data[i];
        if (std::abs(error)<.8*c.scale)
            for (int j=0;j<taps;++j) a[j][taps]+=(.08/energy)*error*std::conj(raw[i-2+j]);
    }
    return true;
}

struct Candidate {
    Mode mode=Mode::Auto;
    double omega=0, offset=0, cost=1e9;
};
Candidate search(std::span<const cf32> x,const Constellation& c,double omega,double period) {
    Candidate best;
    const int count=int(x.size()/period)-5;
    std::vector<Complex> z;
    const int stride=std::max(1,count/512);
    z.reserve(count/stride+1);
    for (int tick=0;tick<32;++tick) {
        const double offset=(2+tick/32.)*period;
        z.clear();
        for (int i=0;i<count;i+=stride) {
            const auto t=offset+i*period;
            z.push_back(interpolate(x,t)*std::polar(1.,-omega*t));
        }
        auto cost=align(z,c).cost;
        if (cost<best.cost) best={c.mode,omega,offset,cost};
    }
    return best;
}


// Energy hysteresis on blocks rejects isolated samples and bridges short
// fades. The longest complete active span is used for clock acquisition.
bool findBurst(std::span<const cf32> x,VectorResult& out) {
    constexpr std::size_t block=16;
    std::vector<double> power(x.size()/block);
    for (std::size_t i=0;i<power.size()*block;++i) power[i/block]+=std::norm(Complex(x[i]));
    auto sorted=power;
    std::sort(sorted.begin(),sorted.end());
    const double low=sorted[sorted.size()/16],high=sorted[sorted.size()-std::max<std::size_t>(2,sorted.size()/64)];
    if (!(high>std::max(1.e-12,low*10))) return false;
    const double open=low+.15*(high-low),close=low+.035*(high-low);
    std::size_t best=0,begin=0,last=0;
    bool on=false;
    for (std::size_t i=0;i<=power.size();++i) {
        if (i<power.size() && !on && power[i]>open) {begin=i;on=true;}
        if (!on) continue;
        if (i<power.size() && power[i]>close) last=i;
        if (i<power.size() && i-last<=2) continue;
        on=false;
        const auto length=last+1-begin;
        if (length*block<256) continue;
        ++out.bursts;
        if (length>best) {
            out.begin=begin*block;
            out.end=(last+1)*block;
            best=length;
        }
    }
    return best!=0;
}

// Symmetric 16-symbol support, unit energy, analytic limits at both
// removable singularities. Trim all transients, preserving sample times.
std::vector<cf32> referenceFilter(std::span<const cf32> x,double period,double beta,
                                  ReferenceFilter type,double omega) {
    const auto radius=std::size_t(std::ceil(8*period));
    const auto length=2*radius+1;
    const auto n=std::bit_ceil(x.size()+length-1);
    Fft fft(n);
    auto* a=fft.input();
    std::fill_n(a,n,cf32{});
    double energy=0;
    for (std::size_t j=0;j<length;++j) {
        const auto t=(double(j)-radius)/period;
        double h=0;
        if (type==ReferenceFilter::RootRaisedCosine) {
            if (std::abs(t)<1.e-9) h=1+beta*(4/kPi-1);
            else if (std::abs(std::abs(4*beta*t)-1)<1.e-8)
                h=beta/std::sqrt(2.)*((1+2/kPi)*std::sin(kPi/(4*beta))+(1-2/kPi)*std::cos(kPi/(4*beta)));
            else h=(std::sin(kPi*t*(1-beta))+4*beta*t*std::cos(kPi*t*(1+beta)))/
                    (kPi*t*(1-16*beta*beta*t*t));
        } else {
            if (std::abs(t)<1.e-9) h=1;
            else if (std::abs(std::abs(2*beta*t)-1)<1.e-8) h=.5*beta*std::sin(kPi/(2*beta));
            else h=std::sin(kPi*t)*std::cos(kPi*beta*t)/(kPi*t*(1-4*beta*beta*t*t));
        }
        a[j]=float(h);
        energy+=h*h;
    }
    const auto* spectrum=fft.executePrepared();
    std::vector<cf32> kernel(spectrum,spectrum+n);
    for (std::size_t j=0;j<x.size();++j) a[j]=x[j]*cf32(std::polar(1.,-omega*j));
    std::fill(a+x.size(),a+n,cf32{});
    spectrum=fft.executePrepared();
    for (std::size_t i=0;i<n;++i) a[i]=std::conj(spectrum[i]*kernel[i]);
    const auto* y=fft.executePrepared();
    const auto scale=float(1./(n*std::sqrt(energy)));
    std::vector<cf32> result(x.size()-length+1);
    for (std::size_t i=0;i<result.size();++i) result[i]=std::conj(y[i+length-1])*scale;
    return result;
}

// Fit a full two-axis linear model (including an independent DC term).
// The reported imbalance is relative to the decided symbols at this tap.
template<class Result>
void iqBalance(std::span<const SymbolPoint> points,Result& out) {
    std::array<double,2> d{};
    Complex mean{};
    for (const auto& p:points) {
        d[0]+=p.ideal.real();
        d[1]+=p.ideal.imag();
        mean+=p.measured;
    }
    for (auto& a:d) a/=points.size();
    mean/=double(points.size());
    double ii=0,iq=0,qq=0;
    Complex zi{},zq{};
    for (const auto& p:points) {
        const double i=p.ideal.real()-d[0],q=p.ideal.imag()-d[1];
        const Complex z=Complex(p.measured)-mean;
        ii+=i*i;iq+=i*q;qq+=q*q;
        zi+=i*z;zq+=q*z;
    }
    const auto det=ii*qq-iq*iq;
    if (!(det>1.e-6*(ii+qq)*(ii+qq))) return;
    const auto i=(zi*qq-zq*iq)/det,q=(zq*ii-zi*iq)/det;
    if (std::min(std::abs(i),std::abs(q))<1.e-6) return;
    out.iqValid=true;
    out.iqGainDb=20*std::log10(std::abs(i)/std::abs(q));
    out.iqSkewDeg=std::remainder(std::arg(q*std::conj(i))*deg-90,360.);
}

// Second-order Gardner loop with a fractional-sample interpolator. Corrections
// apply to future symbols. The bounded NCO cannot turn around or jump a burst.
std::vector<double> recoverTiming(std::span<const cf32> x,const Candidate& c,double period,
                                  bool track,double& estimated) {
    estimated=period;
    std::vector<double> times;
    const auto count=std::size_t(x.size()/period)-5;
    auto at=[&](double t){return interpolate(x,t)*std::polar(1.,-c.omega*t);};
    double t=c.offset,integrator=0,average=0;
    Complex previous{};
    for (std::size_t i=0;i<count && t+period*1.05+3<x.size();++i) {
        double feedback=0;
        if (track) {
            const auto z=at(t);
            if (i) {
                const auto mid=at((t+times.back())*.5);
                const auto e=std::real((previous-z)*std::conj(mid));
                const auto error=std::clamp(e/std::max(.25,.5*(std::norm(previous)+std::norm(z))),-1.,1.);
                average+=.12*(error-average);
                integrator=std::clamp(integrator+.00003*average,-.01,.01);
                feedback=.008*average;
            }
            previous=z;
        }
        times.push_back(t);
        t+=period*(1+integrator+feedback);
    }
    if (track && times.size()>16) {
        const auto start=times.size()/4;
        estimated=(times.back()-times[start])/(times.size()-1-start);
    }
    return times;
}

void trackPhase(std::vector<Complex>& symbols,const Constellation& table,std::vector<double>& phases) {
    double phase=0,velocity=0;
    for (std::size_t i=0;i<symbols.size();++i) {
        phases[i]=phase*deg;
        auto& z=symbols[i];
        z*=std::polar(1.,-phase);
        const Complex d=table.points[table.nearest(z)];
        const double error=std::clamp(std::imag(z*std::conj(d))/std::max(.35,std::norm(d)),-.35,.35);
        velocity=std::clamp(velocity+.001*error,-.015,.015);
        phase+=velocity+.095*error;
    }
}

// Resolve the half-symbol stagger before slicing. A 90 degree rotation
// exchanges the two arms, so both possible axes must be considered.
double staggered(std::span<const cf32> x,double period,Candidate& c) {
    Complex phasor{};
    for (std::size_t i=0;i<x.size();++i)
        phasor+=moment(Complex(x[i])*std::polar(1.,-c.omega*i),4);
    const auto phase=std::arg(-phasor)/4.;
    const auto count=std::size_t(x.size()/period)-5;
    double angle=0;
    c.cost=1.e9;
    for (int branch=0;branch<2;++branch) for (int tick=0;tick<32;++tick) {
        const auto offset=period*(2+tick/32.);
        const auto theta=phase+branch*kPi/2;
        double energy=0,sum=0;
        for (std::size_t j=0;j<count;j+=1+count/1024) {
            const double t=offset+j*period, u=t+.5*period;
            const auto i=(interpolate(x,t)*std::polar(1.,-theta-c.omega*t)).real();
            const auto q=(interpolate(x,u)*std::polar(1.,-theta-c.omega*u)).imag();
            energy+=i*i+q*q;
            sum+=std::abs(i)+std::abs(q);
        }
        const auto cost=energy/std::max(1.e-12,sum*sum);
        if (cost<c.cost) {c.cost=cost;c.offset=offset;angle=theta;}
    }
    return angle;
}
} // namespace

bool VectorSettings::valid() const {
    return mode>=Mode::Auto && mode<=Mode::Gmsk && baud>=0 && baud<=1.e7 &&
        filter>=ReferenceFilter::None && filter<=ReferenceFilter::RaisedCosine &&
        rolloff>=0 && rolloff<=1 && gaussianBt>=.2 && gaussianBt<=1 &&
        (!frequencyMode(mode) || (baud>0 && !equalize && !trackClock && !trackPhase && filter==ReferenceFilter::None)) &&
        (mode!=Mode::Oqpsk || (baud>0 && !trackClock));
}

void recoverFrequencySymbols(std::span<const cf32>,const VectorSettings&,VectorResult&);

VectorResult analyzeVector(std::span<const cf32> iq,double sampleRate,VectorSettings s) {
    VectorResult out;
    using State=VectorResult::State;
    if (!s.valid()) {out.state=State::InvalidSettings;return out;}
    if (!(sampleRate>0 && sampleRate<=1e9) || s.baud>sampleRate*.5 || iq.size()<256 || iq.size()>65536) {
        out.state=State::Insufficient;
        return out;
    }
    out.sampleRate=sampleRate;
    out.end=iq.size();
    for (const auto z:iq) if (!std::isfinite(std::norm(z))) return out;
    if (s.burst) {
        if (!findBurst(iq,out)) {out.state=State::NoBurst;return out;}
        iq=iq.subspan(out.begin,out.end-out.begin);
    }
    double power=0;
    Complex step{};
    for (std::size_t i=0;i<iq.size();++i) {
        power+=std::norm(Complex(iq[i]));
        if (i) step+=Complex(iq[i])*std::conj(Complex(iq[i-1]));
    }
    if (!(power>1e-14*iq.size()) || !std::isfinite(power)) return out;
    std::vector<cf32> x(iq.begin(),iq.end());
    const float normalize=float(std::sqrt(iq.size()/power));
    for (auto& v:x) v*=normalize;
    double clock=s.baud/sampleRate;
    if (!clock || s.trackClock) {
        Lines spectral(x.size());
        const auto measured=clockRate(x,spectral,step);
        if (!clock || (measured>0 && std::abs(measured/clock-1)<.01)) clock=measured;
    }
    if (!(clock>0 && clock<=.5)) {out.state=State::NoClock;return out;}
    out.baud=clock*sampleRate;
    const auto period=1./clock;
    if (clock*x.size()<69) {out.state=State::Insufficient;return out;}
    if (frequencyMode(s.mode)) {
        recoverFrequencySymbols(x,s,out);
        return out;
    }
    std::size_t guard=0;
    double removed=0;
    if (s.filter!=ReferenceFilter::None) {
        guard=std::size_t(std::ceil(8*period));
        if ((x.size()-2*guard)*clock<69) {out.state=State::Insufficient;return out;}
        removed=std::arg(step);
        x=referenceFilter(x,period,s.rolloff,s.filter,removed);
        step={};
        for (std::size_t i=1;i<x.size();++i) step+=Complex(x[i])*std::conj(Complex(x[i-1]));
    }
    std::array<std::optional<double>,13> offsets{};
    Candidate best;
    double score=1e8;
    Lines spectral(x.size());
    for (auto m:{Mode::Bpsk,Mode::Qpsk,Mode::Psk8,Mode::Qam16,Mode::Qam64,Mode::Qam256,Mode::Qam1024,
                 Mode::Apsk16,Mode::Oqpsk}) {
        if (s.mode!=Mode::Auto ? s.mode!=m : m==Mode::Oqpsk || m==Mode::Apsk16) continue;
        const Constellation table(m);
        if (s.mode==Mode::Auto && table.order>=256 && clock*x.size()<table.order) continue;
        const auto k=table.symmetry;
        if (!offsets[k]) {
            const auto folded=spectral.strongest([&](std::size_t i){return moment(x[i],k);});
            // First-lag phase resolves the M-th-power frequency ambiguity.
            const auto turns=std::round(k*std::arg(step)/kTwoPi-folded);
            offsets[k]=(folded+turns)*kTwoPi/k;
        }
        auto candidate=search(x,table,*offsets[k],period);
        // Penalize a dense alphabet's nearest-neighbour advantage on noise.
        const auto merit=candidate.cost*(1.+.035*table.order)+.000002*table.order;
        if (merit<score) {best=candidate;score=merit;}
    }
    out.state=State::Unlocked;
    if (best.mode==Mode::Auto) return out;
    const Constellation table(best.mode);
    out.mode=best.mode;
    const bool stagger=best.mode==Mode::Oqpsk;
    const double axis=stagger ? staggered(x,period,best) : 0.;
    out.timing=best.offset/period-2;
    double estimated=period;
    const auto times=recoverTiming(x,best,period,s.trackClock,estimated);
    const auto count=times.size();
    if (count<64) {out.state=State::Insufficient;return out;}
    out.baud=sampleRate/estimated;
    out.clockPpm=1.e6*(out.baud/(s.baud>0 ? s.baud : clock*sampleRate)-1.);
    std::vector<Complex> symbols(count);
    auto derotated=[&](double t) {return interpolate(x,t)*std::polar(1.,-best.omega*t-axis);};
    Fit fit;
    for (int pass=0;pass<3;++pass) {
        for (std::size_t i=0;i<count;++i) {
            const auto t=times[i];
            symbols[i]=derotated(t);
            if (stagger) symbols[i].imag(derotated(t+.5*period).imag());
        }
        fit=align(symbols,table);
        if (!(fit.cost<1e8)) return out;
        for (auto& z:symbols) z*=fit.gain;
        if (pass==2 || stagger) break;
        double slope=0,energy=0;
        for (std::size_t i=0;i<count;++i) {
            const auto z=symbols[i];
            const Complex d=table.points[table.nearest(z)];
            const double t=times[i]-.5*(times.front()+times.back());
            slope+=t*std::arg(z*std::conj(d));
            energy+=t*t;
        }
        best.omega+=slope/energy;
    }
    out.offsetHz=std::remainder(best.omega+removed,kTwoPi)*sampleRate/kTwoPi;
    // Reference carrier phase to sample zero of the original capture, not
    // the first sample remaining after the burst gate and filter guards.
    // Of equivalent Gray rotations choose the one with the smallest initial
    // phase. Absolute transmitter axes still require a known preamble.
    const auto initial=std::remainder(axis-std::arg(fit.gain)-guard*best.omega-
                                      out.begin*(removed+best.omega),kTwoPi);
    const double sector=stagger ? kPi : kTwoPi/(best.mode==Mode::Apsk16 ? 4 : table.symmetry);
    const auto phase0=std::remainder(initial,sector);
    const auto rotation=std::polar(1.,initial-phase0);
    for (auto& z:symbols) z*=rotation;
    fit.gain*=rotation;
    out.phaseDeg=phase0*deg;
    std::vector<double> phases(count);
    if (s.trackPhase) trackPhase(symbols,table,phases);
    const auto split=count/2;
    const auto raw=symbols;
    out.equalized=s.equalize && count>=160 && equalize(symbols,table,split);
    const std::size_t start=out.equalized ? split+2 : 0;
    const std::size_t stop=out.equalized ? count-2 : count;
    double sum=0,ref=0,peak=0,phase=0,amplitude=0,before=0,beforeRef=0;
    std::vector<unsigned> occupancy(table.order);
    out.symbols.reserve(stop-start);
    for (auto i=start;i<stop;++i) {
        const auto z=symbols[i];
        const auto index=table.nearest(z);
        const Complex d=table.points[index];
        ++occupancy[index];
        ref+=std::norm(d);
        const auto squared=std::norm(z-d);
        sum+=squared;
        peak=std::max(peak,squared);
        const Complex rawDecision=table.points[table.nearest(raw[i])];
        before+=std::norm(raw[i]-rawDecision);
        beforeRef+=std::norm(rawDecision);
        const auto error=std::arg(z*std::conj(d));
        phase+=error*error;
        const auto magnitude=std::abs(z)-std::abs(d);
        amplitude+=magnitude*magnitude;
        SymbolPoint point{cf32(z),cf32(d),table.gray(index)};
        point.sample=out.begin+guard+times[i];
        point.evmPercent=100*std::sqrt(squared);
        point.magnitudePercent=100*magnitude;
        point.phaseDeg=deg*error;
        point.timingSamples=times[i]-(best.offset+i*(s.baud>0 ? sampleRate/s.baud : period));
        point.trackedPhaseDeg=phases[i];
        out.symbols.push_back(point);
    }
    const auto used=std::count_if(occupancy.begin(),occupancy.end(),[](unsigned n){return n!=0;});
    const auto limit=table.order<=4 ? .34 : table.order==8 ? .24 : table.order==16 ? .19 :
                     table.order==64 ? .095 : table.order==256 ? .044 : .022;
    if (used<int(table.order/2+1) || *std::max_element(occupancy.begin(),occupancy.end())>.85*(stop-start) ||
        !(sum<ref*limit*limit)) {out.symbols.clear(); return out;}
    out.state=State::Locked;
    out.constellation=table.points;
    out.evmPercent=100*std::sqrt(sum/ref);
    out.rawEvmPercent=100*std::sqrt(before/beforeRef);
    out.peakPercent=100*std::sqrt(peak*(stop-start)/ref);
    out.merDb=-10*std::log10(std::max(1e-16,sum/ref));
    out.phaseRmsDeg=deg*std::sqrt(phase/(stop-start));
    out.magnitudeRmsPercent=100*std::sqrt(amplitude/ref);
    const double rms=std::sqrt(ref/(stop-start));
    out.bits.reserve(out.symbols.size()*table.width);
    for (auto& z:out.symbols) {
        z.evmPercent/=rms;
        z.magnitudePercent/=rms;
        for (unsigned bit=table.width;bit>0;--bit)
            out.bits.push_back((z.code>>(bit-1))&1 ? '1' : '0');
    }
    iqBalance(out.symbols,out);
    for (std::size_t i=start+1;i<stop && out.eye.size()<65*64;++i) {
        for (int p=-32;p<=32;++p) {
            const auto t=times[i]+p*period/32.;
            auto z=derotated(t);
            if (stagger) z.imag(derotated(t+.5*period).imag());
            out.eye.emplace_back(z*fit.gain);
        }
    }
    return out;
}

BitErrors compareBits(std::string_view received,std::string_view known,std::size_t frameBits) {
    BitErrors out;
    if (received.find_first_not_of("01")!=std::string_view::npos ||
        known.find_first_not_of("01")!=std::string_view::npos) return {};
    bool wrong=false;
    for (std::size_t i=0;i<std::min(received.size(),known.size());++i) {
        if (received[i]!=known[i]) { ++out.errors; wrong=true; }
        ++out.bits;
        if (frameBits && out.bits%frameBits==0) {++out.frames;out.failed+=wrong;wrong=false;}
    }
    return out;
}

VectorReference matchReference(const VectorResult& capture,std::string_view known,
                               std::size_t training,std::size_t frameBits) {
    using State=VectorReference::State;
    if (capture.state!=VectorResult::State::Locked || capture.mode<Mode::Bpsk || capture.mode>Mode::Oqpsk ||
        capture.symbols.size()>32768 || !frameBits || training<32 || training>256 ||
        known.find_first_not_of("01")!=std::string_view::npos) return {};
    const Constellation table(capture.mode);
    if (known.size()%table.width) return {};
    const auto count=known.size()/table.width;
    if (count<training+16 || count>capture.symbols.size()) return {State::TooShort};
    std::vector<Complex> alphabet(table.order);
    for (unsigned i=0;i<table.order;++i) alphabet[table.gray(i)]=table.points[i];
    std::vector<Complex> ref(count);
    double trainEnergy=0;
    Complex sum{};
    for (std::size_t i=0;i<count;++i) {
        unsigned code=0;
        for (unsigned k=0;k<table.width;++k) code=2*code+unsigned(known[i*table.width+k]-'0');
        ref[i]=alphabet[code];
        if (i<training) {
            trainEnergy+=std::norm(ref[i]);
            sum+=ref[i];
        }
    }
    if (std::norm(sum)>.85*trainEnergy*training) return {State::Ambiguous};
    VectorReference out;
    double best=0,runner=0;
    Complex response{};
    for (std::size_t offset=0;offset+count<=capture.symbols.size();++offset) {
        Complex cross{};
        double power=0;
        for (std::size_t i=0;i<training;++i) {
            const Complex z=capture.symbols[offset+i].measured;
            cross+=z*std::conj(ref[i]);
            power+=std::norm(z);
        }
        if (!(power>1.e-12 && std::isfinite(power))) continue;
        const auto score=std::norm(cross)/(power*trainEnergy);
        if (score>best) {
            runner=best;
            best=score;
            out.start=offset;
            response=cross/trainEnergy;
        } else runner=std::max(runner,score);
    }
    // Do not choose the shift with the lowest payload BER. That would
    // bias the reported error rate and hide ambiguous repeated preambles.
    if (best<.81) return {State::NoMatch};
    if (runner>.90*best) return {State::Ambiguous};
    std::vector<SymbolPoint> preamble(training);
    for (std::size_t i=0;i<training;++i)
        preamble[i]={capture.symbols[out.start+i].measured,cf32(ref[i])};
    iqBalance(preamble,out);
    double signal=0,error=0;
    std::string decisions;
    decisions.reserve((count-training)*table.width);
    for (auto i=training;i<count;++i) {
        const auto z=Complex(capture.symbols[out.start+i].measured)/response;
        if (!std::isfinite(std::norm(z))) return {};
        signal+=std::norm(ref[i]);
        error+=std::norm(z-ref[i]);
        const auto code=table.gray(table.nearest(z));
        for (unsigned b=table.width;b>0;--b) decisions.push_back((code>>(b-1))&1 ? '1' : '0');
    }
    out.errors=compareBits(decisions,known.substr(training*table.width),frameBits);
    out.correlation=std::sqrt(std::min(1.,best));
    out.phaseDeg=std::arg(response)*deg;
    out.evmPercent=100*std::sqrt(error/signal);
    out.merDb=-10*std::log10(std::max(1.e-16,error/signal));
    out.training=training;
    out.state=State::Matched;
    return out;
}

} // namespace sdrx
