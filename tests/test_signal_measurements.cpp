// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/VectorAnalyzer.h"
#include "dsp/OfdmAnalyzer.h"
#include "dsp/Fft.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <limits>
#include <random>

using namespace sdrx;
namespace {
using C=std::complex<double>;
using State=VectorResult::State;
constexpr double rate=48000;
cf32 tone(double phase) {return cf32(std::polar(1.,phase));}
double sqr(double v) {return v*v;}

std::vector<cf32> qam(unsigned side,unsigned seed) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> noise(0,.0025f);
    std::vector<cf32> iq(16384);
    cf32 z{};
    for (std::size_t i=0;i<iq.size();++i) {
        if (i%4==0) {
            auto level=[&]{return float(2.*(rng()%side)+1-side);};
            z=cf32(level(),level())*float(std::sqrt(1.5/(side*side-1)));
        }
        iq[i]=.23f*(z*tone(.27-kTwoPi*72.37*i/rate)+cf32(noise(rng),noise(rng)));
    }
    return iq;
}
}

TEST_CASE("Resolve dense QAM and score Gray payloads across the old 64 point boundary","[vsa-dense]") {
    for (auto side:{16u,32u}) {
        const auto mode=side==16 ? VectorMode::Qam256 : VectorMode::Qam1024;
        const auto r=analyzeVector(qam(side,7341+side),rate,{});
        CAPTURE(side,int(r.state),int(r.mode),r.baud,r.offsetHz,r.evmPercent);
        REQUIRE(r.state==State::Locked);
        CHECK(r.mode==mode);
        CHECK(std::abs(r.offsetHz+72.37)<.12);
        CHECK(std::abs(r.baud-12000)<.3);
        CHECK(r.evmPercent<.85);
        CHECK(r.constellation.size()==side*side);
        const unsigned width=side==16 ? 8 : 10;
        REQUIRE(r.bits.size()==width*r.symbols.size());
        auto known=r.bits.substr(width*102,512*width);
        known[300*width+3]=known[300*width+3]=='0' ? '1' : '0';
        const auto match=matchReference(r,known,96,128);
        CHECK(match.state==VectorReference::State::Matched);
        CHECK(match.start==102);
        CHECK(match.errors.errors==1);
        CHECK(match.errors.bits==(512-96)*width);
    }
}

TEST_CASE("The VSA reports physical IQ imbalance and an internally consistent error trace on a burst","[vsa-burst]") {
    std::vector<cf32> iq(16384);
    std::mt19937 rng(231);
    const auto q=tone(kPi/2+3.*kPi/180);
    for (auto [start,stop]:{std::pair{512,1536},std::pair{3200,14400}}) {
        cf32 z;
        for (int i=start;i<stop;++i) {
            if (i%8==0) z=.3f*(cf32(rng()&1 ? 1.08f : -1.08f,0)+q*float((rng()&1) ? 1 : -1));
            iq[i]=z*tone(kTwoPi*53.2*i/rate);
        }
    }
    VectorSettings settings{VectorMode::Qpsk,6000};
    settings.burst=true;
    const auto r=analyzeVector(iq,rate,settings);
    REQUIRE(r.state==State::Locked);
    CHECK(r.bursts==2);
    CHECK(r.begin==3200);
    CHECK(r.end==14400);
    CHECK(r.iqValid);
    CHECK(std::abs(r.iqGainDb-20*std::log10(1.08))<.03);
    CHECK(std::abs(r.iqSkewDeg-3)<.08);
    CHECK(r.symbols.front().sample>=r.begin);
    CHECK(r.symbols.back().sample<r.end);
    double evm=0,amp=0,phase=0,peak=0,last=0;
    bool monotonic=true;
    for (const auto& p:r.symbols) {
        evm+=sqr(p.evmPercent);
        amp+=sqr(p.magnitudePercent);
        phase+=sqr(p.phaseDeg);
        peak=std::max(peak,p.evmPercent);
        monotonic&=p.sample>last;
        last=p.sample;
    }
    CHECK(monotonic);
    CHECK(std::abs(std::sqrt(evm/r.symbols.size())-r.evmPercent)<1.e-6);
    CHECK(std::abs(std::sqrt(amp/r.symbols.size())-r.magnitudeRmsPercent)<1.e-6);
    CHECK(std::abs(std::sqrt(phase/r.symbols.size())-r.phaseRmsDeg)<1.e-6);
    CHECK(std::abs(peak-r.peakPercent)<1.e-6);
    CHECK(std::abs(r.phaseDeg)<4.);
    // Rotate the entire received record by one quadrant. The preamble,
    // rather than the blind initial phase convention, fixes the axis labels.
    auto rotated=r;
    for (auto& p:rotated.symbols) p.measured*=cf32(0,1);
    const auto known=matchReference(rotated,r.bits.substr(144,1024),128,96);
    REQUIRE(known.state==VectorReference::State::Matched);
    CHECK(known.iqValid);
    CHECK(std::abs(known.iqGainDb-20*std::log10(1.08))<.03);
    CHECK(std::abs(known.iqSkewDeg-3)<.08);
    CHECK(known.errors.errors==0);
    std::fill(iq.begin(),iq.end(),cf32{1,0});
    CHECK(analyzeVector(iq,rate,settings).state==State::NoBurst);
}

TEST_CASE("16APSK inner and outer rings, and half-symbol OQPSK arms","[vsa-stagger]") {
    std::mt19937 rng(2329);
    for (auto mode:{VectorMode::Apsk16,VectorMode::Oqpsk}) {
        std::vector<cf32> iq(16384);
        cf32 z(.4f,.4f);
        for (std::size_t i=0;i<iq.size();++i) {
            if (mode==VectorMode::Oqpsk) {
                if (i%8==0) z.real((rng()&1) ? .4f : -.4f);
                if (i%8==4) z.imag((rng()&1) ? .4f : -.4f);
            } else if (i%8==0) {
                const auto k=rng()%16;
                z=k<4 ? .18f*tone(kPi/4+k*kPi/2) : .513f*tone(kPi/12+(k-4)*kPi/6);
            }
            iq[i]=z*tone(.07+78.*kTwoPi*i/rate);
        }
        const auto r=analyzeVector(iq,rate,{mode,6000});
        CAPTURE(int(mode),int(r.state),r.evmPercent,r.offsetHz);
        REQUIRE(r.state==State::Locked);
        CHECK(std::abs(r.offsetHz-78)<.1);
        CHECK(r.evmPercent<1.);
        CHECK(r.bits.size()==r.symbols.size()*(mode==VectorMode::Oqpsk ? 2 : 4));
    }
}

TEST_CASE("Frequency discriminator fits FSK levels and the Gaussian MSK pulse","[vsa-frequency]") {
    std::mt19937 rng(2026);
    for (auto mode:{VectorMode::Fsk2,VectorMode::Fsk4,VectorMode::Gmsk}) {
        const int levels=mode==VectorMode::Fsk4 ? 4 : 2;
        const double outer=mode==VectorMode::Gmsk ? 1500. : levels==2 ? 875. : 2550.;
        std::vector<double> symbols(2054);
        for (auto& z:symbols) z=2.*(rng()%levels)/(levels-1)-1;
        std::vector<cf32> iq(16384);
        double phase=1.2;
        for (std::size_t i=0;i<iq.size();++i) {
            const int j=int(i/8)+3;
            double d=symbols[j];
            if (mode==VectorMode::Gmsk) {
                const double u=(i%8)/8.;
                constexpr double a=1.600933877;
                d=0;
                for (int k=-2;k<=2;++k) d+=.5*symbols[j+k]*(std::erf(a*(u-k))-std::erf(a*(u-k-1)));
            }
            phase+=kTwoPi*(outer*d-102.25)/rate;
            iq[i]=.41f*tone(phase);
        }
        const auto r=analyzeVector(iq,rate,{mode,6000});
        CAPTURE(int(mode),int(r.state),r.deviationHz,r.offsetHz,r.frequencyErrorHz);
        REQUIRE(r.state==State::Locked);
        CHECK(std::abs(r.offsetHz+102.25)<.1);
        CHECK(std::abs(r.deviationHz-outer)<.2);
        CHECK(r.frequencyErrorHz<.5);
        CHECK(r.bits.size()==r.symbols.size()*(levels==4 ? 2 : 1));
        CHECK(!r.iqValid);
    }
    CHECK_FALSE((VectorSettings{VectorMode::Fsk2,0}.valid()));
}

TEST_CASE("Pulse-shaped QPSK tracks timing drift and a slow phase wobble on a fractional clock","[vsa-rrc]") {
    // Independent analytic transmit pulse. Include both removable limits.
    constexpr double roll=.25;
    const auto pulse=[](double t) {
        if (std::abs(t)<1.e-9) return 1.-roll+4*roll/kPi;
        if (std::abs(std::abs(t)-1)<1.e-9) return -roll*(1.-2/kPi)/std::sqrt(2.);
        return (std::cos((1+roll)*kPi*t)+std::sin((1-roll)*kPi*t)/(4*roll*t))
            *(4*roll/kPi)/(1.-sqr(4*roll*t));
    };
    std::mt19937 rng(8231);
    std::vector<cf32> z(4200);
    for (auto& symbol:z) symbol=tone(kPi/4+(rng()%4)*kPi/2);
    std::vector<cf32> iq(32768);
    constexpr double period=7.9952;
    for (std::size_t i=0;i<iq.size();++i) {
        const double t=12.25+i/period;
        C v{};
        for (int k=int(t)-8;k<=int(t)+8;++k) v+=C(z[k])*pulse(t-k);
        iq[i]=cf32(.25*v)*tone(.1+2*kPi*61.1*i/rate+.085*std::sin(.0012*i));
    }
    VectorSettings settings{VectorMode::Qpsk,6000};
    settings.filter=ReferenceFilter::RootRaisedCosine;
    settings.rolloff=roll;
    settings.trackClock=true;
    settings.trackPhase=true;
    const auto r=analyzeVector(iq,rate,settings);
    CAPTURE(int(r.state),r.offsetHz,r.baud,r.clockPpm,r.evmPercent,r.phaseRmsDeg);
    REQUIRE(r.state==State::Locked);
    CHECK(std::abs(r.offsetHz-61.1)<.1);
    CHECK(std::abs(r.baud-rate/period)<.4);
    CHECK(std::abs(r.clockPpm-600)<65);
    CHECK(r.evmPercent<4.);
    CHECK(r.phaseRmsDeg<1.);
    double phase=0;
    for (auto& p:r.symbols) phase=std::max(phase,std::abs(p.trackedPhaseDeg));
    CHECK(phase>3.);
    CHECK(r.symbols.front().sample>=8*period);
    CHECK(r.symbols.back().timingSamples< -12.);
}

TEST_CASE("Raised cosine reference resolves an impulse train and the clock guard rejects invalid inputs","[vsa-rc]") {
    std::mt19937 rng(9);
    std::vector<cf32> iq(16384);
    for (std::size_t i=0;i<iq.size();i+=8) iq[i]=tone(kPi/4+(rng()%4)*kPi/2);
    VectorSettings s{VectorMode::Qpsk,6000};
    s.rolloff=.5;
    s.filter=ReferenceFilter::RaisedCosine;
    auto r=analyzeVector(iq,rate,s);
    REQUIRE(r.state==State::Locked);
    CHECK(r.evmPercent<.1);
    s.rolloff=std::numeric_limits<double>::quiet_NaN();
    CHECK(analyzeVector(iq,rate,s).state==State::InvalidSettings);
    s.rolloff=.35;
    CHECK(analyzeVector(std::span<const cf32>(iq).first(560),rate,s).state==State::Insufficient);
}

TEST_CASE("Signed pilot CFO, frequency-selective H and common phase are estimated without decisions","[ofdm-pilots]") {
    constexpr int n=128,cp=16,shift=-3,first=31;
    constexpr double frac=60.75;
    const double total=frac+shift*rate/n;
    std::mt19937 rng(7789);
    Fft fft(n);
    std::vector<cf32> x(first);
    OfdmSettings settings{n,8,0};
    settings.modulation=VectorMode::Qam16;
    settings.pilots={{-44,{1,0}},{-18,{0,1}},{9,{-1,0}},{36,{1,0}}};
    const auto channel=[](int k){return cf32(.023f+.0001f*k,.004f-.00009f*k);};
    for (int s=0;x.size()<32768;++s) {
        std::fill_n(fft.input(),n,cf32{});
        for (int k=-44;k<=36;++k) if (k && k!=8) {
            auto axis=[&]{return float(2*int(rng()%4)-3)/std::sqrt(10.f);};
            cf32 z(axis(),axis());
            for (const auto& p:settings.pilots) if (p.bin==k) z=p.reference;
            // A single impaired bin must stand out in the EVM profile.
            if (k==14) z+=cf32(.065f,-.028f);
            fft.input()[(k+n)%n]=std::conj(z*channel(k));
        }
        const auto* wave=fft.executePrepared();
        for (int i=-cp;i<n;++i)
            x.push_back(std::conj(wave[(n+i)%n])*tone(kTwoPi*total*x.size()/rate+.12*std::sin(.41*s)));
    }
    x.resize(32768);
    const auto r=analyzeOfdm(x,rate,settings);
    const auto& t=r.tracking;
    REQUIRE(r.locked());
    REQUIRE(t.valid());
    CHECK(r.first==first);
    CHECK(std::abs(r.offsetHz-frac)<.02);
    CHECK(t.integerOffset==shift);
    CHECK(std::abs(t.totalHz-total)<.02);
    CHECK(t.dataCount==75);
    CHECK(t.kinds[n/2-44]==OfdmTracking::Pilot);
    CHECK(t.kinds[n/2]==OfdmTracking::Null);
    CHECK(t.kinds[n/2+8]==OfdmTracking::Null);
    CHECK(t.kinds[n/2+40]==OfdmTracking::Outside);
    CHECK(t.evm[n/2+14]>6);
    CHECK(t.evm[n/2+14]<8);
    CHECK(t.evm[n/2-17]<.01);
    CHECK(t.evm[n/2+9]<0);
    CHECK(t.evmPercent<1.);
    CHECK(std::abs(std::abs(t.channel[n/2+20])-std::abs(channel(20)))<.00001);
    CHECK(t.phaseDeg.size()==std::size_t(r.symbols));
    CHECK(std::abs(t.phaseDeg[4]-t.phaseDeg[0]-.12*std::sin(.41*4)*180/kPi)<.01);
    settings.pilots.push_back(settings.pilots[0]);
    CHECK_FALSE(settings.valid());
}

TEST_CASE("Pilot aliases must remain unresolved when two compatible grids exist","[ofdm-alias]") {
    constexpr int n=64,cp=16;
    std::mt19937 rng(445);
    Fft fft(n);
    OfdmSettings settings{n,4,0};
    settings.modulation=VectorMode::Qpsk;
    settings.pilots={{-17},{9}};
    std::vector<cf32> x;
    while (x.size()<16384) {
        for (int k=0;k<n;++k) fft.input()[k]=.02f*tone((rng()%4)*kPi/2);
        for (int k:{-17,-13,9,13}) fft.input()[(k+n)%n]=.02f;
        const auto* wave=fft.executePrepared();
        for (int i=-cp;i<n;++i) x.push_back(std::conj(wave[(n+i)%n]));
    }
    const auto r=analyzeOfdm(x,rate,settings);
    REQUIRE(r.locked());
    CHECK(r.tracking.state==OfdmTracking::State::Ambiguous);
    CHECK(r.tracking.evm.empty());
    CHECK(r.tracking.equalized.empty());
}

TEST_CASE("Sign-changing comb pilots follow the first complete symbol, not capture sample zero","[ofdm-polarity]") {
    constexpr int n=64,cp=8;
    std::mt19937 rng(8197);
    Fft fft(n);
    OfdmSettings cfg{n,8,0};
    cfg.modulation=VectorMode::Qpsk;
    cfg.pilots={{-24},{-8},{8},{24}};
    cfg.polarity="+--++-";
    std::vector<cf32> x(13);
    for (int s=0;x.size()<16384;++s) {
        std::fill_n(fft.input(),n,cf32{});
        for (int k=-24;k<=24;++k) if (k)
            fft.input()[(n+k)%n]=.035f*tone(kPi/4+(rng()%4)*kPi/2);
        const auto sign=cfg.polarity[s%cfg.polarity.size()]=='-' ? -1.f : 1.f;
        for (auto p:cfg.pilots) fft.input()[(n+p.bin)%n]=.035f*sign;
        const auto* wave=fft.executePrepared();
        for (int i=-cp;i<n;++i) x.push_back(std::conj(wave[(i+n)%n])*tone(kTwoPi*1503.25*x.size()/rate));
    }
    const auto r=analyzeOfdm(x,rate,cfg);
    REQUIRE(r.tracking.valid());
    CHECK(r.tracking.integerOffset==2);
    CHECK(r.tracking.dataCount==44);
    CHECK(r.tracking.evmPercent<.01);
    CHECK(r.tracking.equalized[n+n/2+8].real()<-.999);
    cfg.polarity="+0-";
    CHECK_FALSE(cfg.valid());
}

TEST_CASE("The decision-directed equalizer follows a change in multipath after training","[vsa-fading]") {
    std::mt19937 rng(8781);
    cf32 prior{},symbol{};
    std::vector<cf32> x(32768);
    for (std::size_t j=0;j<x.size();++j) {
        if (j%8==0) {
            prior=symbol;
            symbol=tone(kPi/4+(rng()%4)*kPi/2);
        }
        const auto echo=j<21000 ? cf32(.09f,.065f) : cf32(-.18f,.035f);
        x[j]=.3f*(symbol+prior*echo)*tone(.2-52.2*kTwoPi*j/rate);
    }
    const auto r=analyzeVector(x,rate,{VectorMode::Qpsk,6000,true});
    REQUIRE(r.state==State::Locked);
    REQUIRE(r.equalized);
    REQUIRE(r.symbols.size()>1000);
    double late=0,early=0;
    for (const auto& s:r.symbols) {
        if (s.sample>30000) late=std::max(late,s.evmPercent);
        if (s.sample>21024 && s.sample<21300) early=std::max(early,s.evmPercent);
    }
    CAPTURE(early,late,r.evmPercent,r.rawEvmPercent);
    CHECK(early>12);
    CHECK(late<4);
    CHECK(r.evmPercent<.5*r.rawEvmPercent);
}

TEST_CASE("4FSK residuals retain signed Hz errors instead of vector EVM","[vsa-hz]") {
    std::mt19937 rng(334);
    std::vector<cf32> x(16384);
    double phase=0,toneHz=0;
    for (std::size_t i=0;i<x.size();++i) {
        if (i%10==0) toneHz=double(int(rng()%4)*2-3)*650.;
        phase+=kTwoPi*(toneHz+134.+12.*std::sin(.0043*i))/rate;
        x[i]=tone(phase);
    }
    const auto r=analyzeVector(x,rate,{VectorMode::Fsk4,4800});
    REQUIRE(r.state==State::Locked);
    double sum=0,mean=0;
    for (const auto& s:r.symbols) {
        sum+=sqr(s.frequencyErrorHz);
        mean+=s.frequencyErrorHz;
    }
    CHECK(std::abs(mean/r.symbols.size())<1.e-4);
    CHECK(std::abs(std::sqrt(sum/r.symbols.size())-r.frequencyErrorHz)<1.e-5);
    CHECK(std::abs(r.frequencyErrorHz-12/std::sqrt(2.))<.5);
    CHECK(r.evmPercent==0);
}

TEST_CASE("Complex SCF preserves phase at odd alpha, integrated PSD and independent noise floor","[scf-surface]") {
    constexpr int n=128,zoom=4;
    const double bin=rate/n,step=bin/zoom;
    const double center=-9*bin,alpha=49*step;
    std::vector<cf32> iq(32768);
    std::mt19937 rng(471912);
    std::normal_distribution<float> noise(0,.002f);
    for (std::size_t i=0;i<iq.size();++i) {
        const auto w=kTwoPi*i/rate;
        iq[i]=.4f*tone((center+alpha*.5)*w+.23)+.6f*tone((center-alpha*.5)*w-.41)
             +cf32(noise(rng),noise(rng));
    }
    const auto r=estimateScf(iq,rate,{n,zoom});
    REQUIRE(r.bins==n);
    CHECK(r.frames==511);
    CHECK(r.alphaHz==step);
    REQUIRE(r.peak==49*n+n/2-9);
    CHECK(std::abs(std::arg(r.density[r.peak])-.64)<.001);
    CHECK(std::abs(std::abs(r.density[r.peak])*r.rbwHz-.24)<.001);
    CHECK(r.coherence[r.peak]>.9999f);
    CHECK(r.coherence[49*n]==-1.f);
    CHECK_FALSE(r.contains(49,0));
    CHECK(r.contains(0,0));
    CHECK_FALSE(r.contains(n,n/2));
    CHECK(std::all_of(r.coherence.begin(),r.coherence.end(),[](auto v){return v==-1 || (v>=0 && v<=1);}));
    double integrated=0;
    for (int i=0;i<n;++i) integrated+=r.density[i].real()*r.binHz;
    CHECK(std::abs(integrated-.52)<.001);
    CHECK(r.coherence[71*n+n/2+26]<.035f);
    CHECK(estimateScf(iq,rate,{128,3}).density.empty());
    iq[9]={0,NAN};
    CHECK(estimateScf(iq,rate).density.empty());
}

TEST_CASE("Frequency smoothing resolves a fine odd cycle bin with a nonzero origin","[scf-focus]") {
    constexpr int n=128,length=32768;
    constexpr double step=rate/length,alpha=3277*step,center=6*rate/n;
    std::vector<cf32> iq(length);
    for (int i=0;i<length;++i) {
        const double t=kTwoPi*i/rate;
        iq[i]=.3f*tone(t*(center+alpha/2)-.7)+.5f*tone(t*(center-alpha/2)+.1);
    }
    const auto r=estimateScf(iq,rate,{n,0,4820});
    REQUIRE(r.bins==n);
    CHECK(r.frequencyAverages==length/n);
    CHECK(r.alphaHz==step);
    CHECK(r.firstAlphaHz>4700);
    REQUIRE(r.peak>=0);
    CHECK(r.alpha(r.peak/n)==alpha);
    CHECK(r.frequency(r.peak%n)==center);
    CHECK(std::abs(std::arg(r.density[r.peak])+.8)<.0001);
    CHECK(std::abs(std::abs(r.density[r.peak])*r.binHz-.15)<1e-5);
    CHECK(r.coherence[r.peak]>.99999f);
    CHECK(r.coherence[r.peak+n*5]<.001f);
    CHECK_FALSE(r.contains(0,0));
    CHECK(r.coherence.front()==-1);
    CHECK(estimateScf(iq,rate,{n,0,NAN}).density.empty());
}

TEST_CASE("Focused PSD integrates both edges on a non-power-of-two observation","[scf-limits]") {
    std::vector<cf32> iq(10500);
    for (std::size_t i=0;i<iq.size();++i) {
        const double t=kTwoPi*i/rate;
        iq[i]=.4f*tone(t*23925.)+.1f*tone(-t*23902.)+.2f*tone(t*9420.);
    }
    const auto r=estimateScf(iq,rate,{64,0,7.});
    REQUIRE(r.bins==64);
    CHECK(r.alpha(0)==0);
    double integrated=0;
    for (int k=0;k<r.bins;++k) integrated+=r.density[k].real()*r.binHz;
    CHECK(std::abs(integrated-.21)<1e-5);
    CHECK(std::abs(r.density.front().real()*r.binHz-.17)<1e-5);
    CHECK(r.coherence.front()==1.f);
    const auto upper=estimateScf(iq,rate,{64,0,60000.});
    CHECK(upper.alpha(63)==rate-upper.alphaHz);
    CHECK_FALSE(upper.contains(63,33));
    CHECK(upper.contains(63,32));
}
