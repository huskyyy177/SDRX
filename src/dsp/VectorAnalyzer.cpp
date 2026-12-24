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

struct Constellation {
    Mode mode;
    unsigned order, symmetry, side, width;
    double scale, rotation;
    std::vector<cf32> points;
    explicit Constellation(Mode m) : mode(m) {
        order=m==Mode::Bpsk ? 2 : m==Mode::Qpsk ? 4 : m==Mode::Psk8 ? 8 : m==Mode::Qam16 ? 16 : 64;
        side=order==16 ? 4 : order==64 ? 8 : 0;
        symmetry=side ? 4 : order;
        width=std::countr_zero(order);
        scale=side ? std::sqrt(1.5/(order-1)) : 1.;
        rotation=(side || order==4) ? kPi/4 : 0;
        for (unsigned i=0;i<order;++i) {
            if (side) points.emplace_back(float((2.*(i/side)+1-side)*scale),float((2.*(i%side)+1-side)*scale));
            else points.emplace_back(std::polar(1.,rotation+i*kTwoPi/order));
        }
    }
    unsigned nearest(Complex z) const {
        if (!side) return unsigned(int(std::round((std::arg(z)-rotation)*order/kTwoPi))+int(order))%order;
        auto axis=[this](double x) {
            return unsigned(std::clamp(int(std::floor((x/scale+side)*.5)),0,int(side)-1));
        };
        return axis(z.real())*side+axis(z.imag());
    }
    unsigned gray(unsigned i) const {
        auto code=[](unsigned x){return x^(x>>1);};
        return side ? code(i/side)*side+code(i%side) : code(i);
    }
};

Complex moment(Complex z,unsigned m) {
    const auto power=std::norm(z);
    if (power<1e-20) return {};
    auto u=z*z/power;
    if (m>=4) u*=u;
    if (m==8) u*=u;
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
    // Least squares gain and phase using hard slicer decisions.
    for (int pass=0;pass<2;++pass) {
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

// Train on the first half only. Tikhonov regularization with an identity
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
        for (int j=0;j<taps;++j) data[i]+=raw[i-2+j]*a[j][taps];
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

} // namespace

VectorResult analyzeVector(std::span<const cf32> iq,double sampleRate,VectorSettings s) {
    VectorResult out;
    using State=VectorResult::State;
    if (!(sampleRate>0 && sampleRate<=1e9) || s.mode<Mode::Auto || s.mode>Mode::Qam64 ||
        !(s.baud>=0 && s.baud<=sampleRate*.5) || iq.size()<256 || iq.size()>65536) {
        out.state=State::Insufficient;
        return out;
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
    Lines spectral(x.size());
    const double clock=s.baud>0 ? s.baud/sampleRate : clockRate(x,spectral,step);
    if (!(clock>0 && clock<=.5)) {out.state=State::NoClock;return out;}
    out.baud=clock*sampleRate;
    const auto period=1./clock;
    if (clock*x.size()<69) {out.state=State::Insufficient;return out;}
    const auto count=std::size_t(x.size()/period)-5;
    std::array<std::optional<double>,9> offsets{};
    Candidate best;
    double score=1e8;
    for (auto m:{Mode::Bpsk,Mode::Qpsk,Mode::Psk8,Mode::Qam16,Mode::Qam64}) {
        if (s.mode!=Mode::Auto && s.mode!=m) continue;
        const Constellation table(m);
        const auto k=table.symmetry;
        if (!offsets[k]) {
            const auto folded=spectral.strongest([&](std::size_t i){return moment(x[i],k);});
            // First-lag phase resolves the M-th-power frequency ambiguity.
            const auto turns=std::round(k*std::arg(step)/kTwoPi-folded);
            offsets[k]=(folded+turns)*kTwoPi/k;
        }
        auto candidate=search(x,table,*offsets[k],period);
        // More decision regions reduce the nearest-neighbor residual even on
        // random samples. Penalize complexity in blind model selection.
        const auto merit=candidate.cost*(1.+.06*table.order)+.00002*table.order;
        if (merit<score) {best=candidate;score=merit;}
    }
    out.state=State::Unlocked;
    if (best.mode==Mode::Auto) return out;
    const Constellation table(best.mode);
    out.mode=best.mode;
    out.timing=best.offset/period-2;
    std::vector<Complex> symbols(count);
    Fit fit;
    for (int pass=0;pass<3;++pass) {
        for (std::size_t i=0;i<count;++i) {
            const auto t=best.offset+i*period;
            symbols[i]=interpolate(x,t)*std::polar(1.,-best.omega*t);
        }
        fit=align(symbols,table);
        if (fit.cost>=1e8) return out;
        for (auto& z:symbols) z*=fit.gain;
        if (pass==2) break;
        double slope=0,energy=0;
        for (std::size_t i=0;i<count;++i) {
            const auto z=symbols[i];
            const Complex d=table.points[table.nearest(z)];
            const double t=(double(i)-.5*(count-1))*period;
            slope+=t*std::arg(z*std::conj(d));
            energy+=t*t;
        }
        best.omega+=slope/energy;
    }
    out.offsetHz=best.omega*sampleRate/kTwoPi;
    out.phaseDeg=-std::arg(fit.gain)*deg;
    const auto split=count/2;
    const auto raw=symbols;
    out.equalized=s.equalize && count>=160 && equalize(symbols,table,split);
    const std::size_t start=out.equalized ? split+2 : 0;
    const std::size_t stop=out.equalized ? count-2 : count;
    double sum=0,ref=0,peak=0,phase=0,amplitude=0,before=0,beforeRef=0;
    std::array<unsigned,64> occupancy{};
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
        out.symbols.push_back({cf32(z),cf32(d),table.gray(index)});
    }
    const auto used=std::count_if(occupancy.begin(),occupancy.end(),[](unsigned n){return n!=0;});
    const auto limit=table.order<=4 ? .34 : table.order==8 ? .24 : table.order==16 ? .19 : .095;
    if (used<int(table.order/2+1) || *std::max_element(occupancy.begin(),occupancy.end())>.85*(stop-start) ||
        !(sum<ref*limit*limit)) { out.symbols.clear(); return out; }
    out.state=State::Locked;
    out.constellation=table.points;
    out.evmPercent=100*std::sqrt(sum/ref);
    out.rawEvmPercent=100*std::sqrt(before/beforeRef);
    out.peakPercent=100*std::sqrt(peak*(stop-start)/ref);
    out.merDb=-10*std::log10(std::max(1e-16,sum/ref));
    out.phaseRmsDeg=deg*std::sqrt(phase/(stop-start));
    out.magnitudeRmsPercent=100*std::sqrt(amplitude/ref);
    out.bits.reserve(out.symbols.size()*table.width);
    for (const auto& z:out.symbols) for (unsigned bit=table.width;bit>0;--bit)
        out.bits.push_back((z.code>>(bit-1))&1 ? '1' : '0');
    for (std::size_t i=start+1;i<stop && out.eye.size()<65*64;++i) {
        for (int p=-32;p<=32;++p) {
            const auto t=best.offset+(double(i)+p/32.)*period;
            out.eye.emplace_back(interpolate(x,t)*std::polar(1.,-best.omega*t)*fit.gain);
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
    if (capture.state!=VectorResult::State::Locked || capture.mode<Mode::Bpsk || capture.mode>Mode::Qam64 ||
        capture.symbols.size()>32768 || !frameBits || training<32 || training>256 ||
        known.find_first_not_of("01")!=std::string_view::npos) return {};
    const Constellation table(capture.mode);
    if (known.size()%table.width) return {};
    const auto count=known.size()/table.width;
    if (count<training+16 || count>capture.symbols.size()) return {State::TooShort};
    std::array<Complex,64> alphabet{};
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
