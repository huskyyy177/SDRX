// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/ChannelProbe.h"
#include "dsp/VectorAnalyzer.h"
#include "dsp/OfdmAnalyzer.h"
#include "dsp/SpectrumEvents.h"
#include "dsp/SpectrumDensity.h"
#include "dsp/AnalysisBank.h"
#include "core/IqBlockPool.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <random>

using namespace sdrx;
namespace {
cf32 oscillator(double hz,double t) { return cf32(std::polar(1.,kTwoPi*hz*t)); }
std::vector<cf32> digital(VectorMode mode,double period,double offset,double noise,float echo=0) {
    std::mt19937 random(1794);
    std::normal_distribution<float> normal(0,float(noise/std::sqrt(2.)));
    std::vector<cf32> out(ChannelProbe::vectorSize);
    const auto order=mode==VectorMode::Bpsk ? 2u : mode==VectorMode::Qpsk ? 4u : mode==VectorMode::Psk8 ? 8u : mode==VectorMode::Qam16 ? 16u : 64u;
    const int side=int(std::sqrt(order));
    int last=-1;
    cf32 prior{},symbol{},current{};
    for (std::size_t i=0;i<out.size();++i) {
        const int index=int(i/period+.31);
        if (index!=last) {
            const int code=int(random()%order);
            symbol=order<=8 ? oscillator(double(code)/order,1.) :
                cf32(float((code%side)*2+1-side),float((code/side)*2+1-side))*float(std::sqrt(1.5/(order-1)));
            current=symbol+echo*prior;
            prior=symbol;
            last=index;
        }
        out[i]=.4f*(current*oscillator(offset,double(i)/48000.)*oscillator(.17,1.)+cf32(normal(random),normal(random)));
    }
    return out;
}
}

TEST_CASE("A known PSK burst uses its preamble to resolve phase and evaluates only the payload","[known-vector]") {
    VectorResult capture;
    capture.mode=VectorMode::Qpsk;
    capture.state=VectorResult::State::Locked;
    std::minstd_rand random(8923);
    std::string known;
    const std::size_t skip=37, training=64, payload=136;
    const auto rotation=std::polar(.83f,float(kPi/2+.13));
    for (std::size_t i=0;i<315;++i) {
        const auto index=unsigned(random()%4);
        const auto code=index^(index>>1);
        if (i>=skip && i<skip+training+payload) {
            known+=char('0'+(code>>1));
            known+=char('0'+(code&1));
        }
        const bool wrong=i==skip+training+1 || i==skip+training+7 || i==skip+training+134;
        const auto sample=rotation*std::polar(1.f,float(kPi/4+(index+unsigned(wrong))*kPi/2));
        capture.symbols.push_back({sample,{},0});
    }
    const auto m=matchReference(capture,known,training,64);
    REQUIRE(m.state==VectorReference::State::Matched);
    CHECK(m.start==skip);
    CHECK(m.training==training);
    CHECK(std::abs(m.phaseDeg-(90+.13*180/kPi))<.001);
    CHECK(m.correlation>.999);
    CHECK(std::abs(m.evmPercent-100.*std::sqrt(6./payload))<.001);
    CHECK(std::abs(m.merDb-10.*std::log10(payload/6.))<.001);
    CHECK(m.errors.errors==3);
    CHECK(m.errors.bits==2*payload);
    CHECK(m.errors.frames==4);
    CHECK(m.errors.failed==1);
    CHECK(matchReference(capture,known+"1",training,64).state==VectorReference::State::Invalid);
    CHECK(matchReference(capture,known.substr(0,130),training,64).state==VectorReference::State::TooShort);
    CHECK(matchReference(capture,std::string(200,'0'),training,64).state==VectorReference::State::Ambiguous);
    auto wrong=known;
    std::reverse(wrong.begin(),wrong.end());
    CHECK(matchReference(capture,wrong,training,64).state==VectorReference::State::NoMatch);
    const auto copy=capture.symbols;
    capture.symbols.insert(capture.symbols.end(),copy.begin(),copy.end());
    CHECK(matchReference(capture,known,training,64).state==VectorReference::State::Ambiguous);
    CHECK(compareBits("10","10x",1).bits==0);
}

TEST_CASE("Reference QAM uses Gray-coded I then Q and detects payload errors after decision lock","[known-vector]") {
    const auto samples=digital(VectorMode::Qam64,6.,-32.5,.001);
    auto qam=analyzeVector(samples,48000,{VectorMode::Qam64,8000});
    REQUIRE(qam.state==VectorResult::State::Locked);
    REQUIRE(qam.symbols.size()>400);
    const auto known=qam.bits.substr(6*43,6*320);
    for (auto& p:qam.symbols) p.measured*=cf32(0,-1);
    qam.symbols[200].measured=-qam.symbols[200].measured;
    const auto fit=matchReference(qam,known,64,128);
    REQUIRE(fit.state==VectorReference::State::Matched);
    CHECK(fit.start==43);
    CHECK(std::abs(fit.phaseDeg+90)<.2);
    CHECK(fit.errors.bits==256*6);
    CHECK(fit.errors.errors==2);
    CHECK(fit.errors.failed==1);
    CHECK(fit.evmPercent>qam.evmPercent);
}

TEST_CASE("IQ consumers share short reads and pin in-flight samples through a display flush","[iq-pages]") {
    IqBlockPool pool(4);
    IqBlockQueue<unsigned> audio(4096,4,1),display(8192,8,2);
    auto write=pool.writable(4096);
    write.front()={1,-2};
    write[30]={7,-1};
    auto first=pool.seal(31);
    REQUIRE(audio.push(first,10));
    REQUIRE(display.push(first,20));
    first={};
    CHECK(audio.writeAvailable()==4065);
    unsigned tag=0;
    auto a=audio.pop(tag);
    REQUIRE(tag==10);
    auto b=display.pop(tag);
    REQUIRE(tag==20);
    REQUIRE(a.samples().data()==write.data());
    CHECK(a.samples().data()==b.samples().data());
    auto next=pool.writable(4096);
    CHECK(next.data()==a.samples().data()+31);
    next.front()={2,3};
    const auto shortRead=pool.seal(5);
    REQUIRE(display.push(shortRead,21));
    REQUIRE(audio.push(shortRead,11));
    display.reset();
    CHECK(display.pop(tag).samples().empty());
    CHECK(audio.pop(tag).samples().size()==5);
    CHECK(tag==11);
    a={};
    // More than four complete rotations, while the display still owns b.
    for (unsigned i=0;i<72;++i) {
        auto dest=pool.writable(4096);
        std::fill(dest.begin(),dest.end(),cf32(float(i),4));
        auto block=pool.seal(dest.size());
        REQUIRE(audio.push(block,i));
        REQUIRE_FALSE(audio.push(block,i+1));
        REQUIRE(audio.pop(tag).samples().front()==cf32(float(i),4));
        REQUIRE(tag==i);
    }
    CHECK(b.samples().front()==cf32(1,-2));
    CHECK(b.samples().back()==cf32(7,-1));
    CHECK(shortRead.samples().front()==cf32(2,3));
}

TEST_CASE("Zoom mixes fractional IF offset, rejects a folded carrier and reports physical RBW","[zoom]") {
    ChannelProbe probe;
    const ZoomSettings cfg{1750,80,.5,0};
    const double rate=48000;
    ProbeFormat fmt{rate,100e6,12000,1100,0};
    const auto plan=ZoomDdc::plan(rate,fmt.shift,cfg);
    REQUIRE(plan.factor>200);
    REQUIRE(plan.rbwHz()<=cfg.rbwHz);
    probe.request(tapBit(ProbeTap::Zoom)|tapBit(ProbeTap::InputIf),ProbeTap::Off,cfg);
    const double wanted=cfg.offsetHz+11.25;
    std::vector<cf32> samples(307);
    ProbeReading reading;
    for (std::size_t start=0;start<rate*6 && !reading.generation;start+=samples.size()) {
        for (std::size_t i=0;i<samples.size();++i) {
            double t=(start+i)/rate;
            samples[i]=.25f*oscillator(wanted-fmt.shift,t)+oscillator(cfg.offsetHz-fmt.shift+plan.rate-21,t);
        }
        probe.beginBlock(fmt);
        probe.complex(ProbeTap::InputIf,samples.data(),samples.size());
        reading=probe.take(ProbeTap::Zoom);
    }
    REQUIRE(reading.samples.size()==plan.size);
    REQUIRE(probe.take(ProbeTap::InputIf).samples.size()==ChannelProbe::fftSize);
    const auto trace=ZoomSpectrum().measure(reading.samples,reading.rate,reading.end,cfg);
    REQUIRE(std::abs(trace.peakHz-wanted)<.02);
    CHECK(std::abs(trace.peakDb+12.041)<.35);
    CHECK(trace.db.at(std::size_t(std::round((cfg.offsetHz-21-trace.firstHz)/plan.binHz()))) < -75);
    fmt.tunedHz+=10;
    probe.beginBlock(fmt);
    probe.complex(ProbeTap::InputIf,samples.data(),samples.size());
    CHECK(probe.take(ProbeTap::Zoom).samples.empty());
    CHECK(!ZoomDdc::plan(rate,0,{23999,400,1,1}).size);
}

TEST_CASE("Zoom display detectors and time-domain video smoothing have distinct units","[zoom-video]") {
    ZoomTrace trace;
    trace.db={0,-20,-20,-20};
    REQUIRE(trace.display(1,Detector::Peak)[0]==0);
    REQUIRE(trace.display(1,Detector::Sample)[0]==-20);
    CHECK(std::abs(trace.display(1,Detector::Rms)[0]-10*std::log10(.2575))<.001);
    CHECK(std::abs(trace.display(1,Detector::Average)[0]-20*std::log10(.325))<.001);
    ZoomSpectrum spectrum;
    ZoomSettings cfg{0,256,5,.25};
    std::vector<cf32> data(512,cf32{1,0});
    auto a=spectrum.measure(data,1024,512,cfg);
    std::fill(data.begin(),data.end(),cf32{.1f,0});
    auto b=spectrum.measure(data,1024,768,cfg);
    REQUIRE(std::abs(a.peakDb)<.01);
    const auto k=1.-std::cos(kTwoPi*.25*.25);
    const double alpha=std::sqrt(k*k+2*k)-k;
    CHECK(std::abs(b.peakDb-10.*std::log10(1.-.99*alpha))<.01);
    spectrum.reset();
    CHECK(std::abs(spectrum.measure(data,1024,256,cfg).peakDb+20)<.01);
}

TEST_CASE("Blind VSA identifies clock, constellation and carrier for five modulations","[vsa-blind]") {
    for (auto mode:{VectorMode::Bpsk,VectorMode::Qpsk,VectorMode::Psk8,VectorMode::Qam16,VectorMode::Qam64}) {
        const double hz=mode==VectorMode::Psk8 ? -180.3 : 137.2;
        const auto data=digital(mode,8.,hz,.023);
        const auto r=analyzeVector(data,48000,{});
        CAPTURE(int(mode),int(r.mode),int(r.state),r.baud,r.offsetHz,r.evmPercent);
        CHECK(r.state==VectorResult::State::Locked);
        CHECK(r.mode==mode);
        CHECK(std::abs(r.baud-6000)<.2);
        CHECK(std::abs(r.offsetHz-hz)<.1);
        CHECK(r.evmPercent>1.5);
        CHECK(r.evmPercent<3.2);
        CHECK(std::abs(r.merDb-20*std::log10(100/r.evmPercent))<1e-6);
        CHECK(r.eye.size()==65*64);
    }
}

TEST_CASE("QPSK fractional clock and decision directed equalizer on held-out symbols","[vsa-equalizer]") {
    auto data=digital(VectorMode::Qpsk,7.68,-203.71,.015,.19f);
    const auto r=analyzeVector(data,48000,{VectorMode::Qpsk,0,true});
    CAPTURE(int(r.state),r.baud,r.offsetHz,r.rawEvmPercent,r.evmPercent);
    REQUIRE(r.state==VectorResult::State::Locked);
    CHECK(std::abs(r.baud-6250)<.3);
    CHECK(std::abs(r.offsetHz+203.71)<.1);
    CHECK(r.equalized);
    // Fractional interpolation can cancel some ISI even before equalization.
    // Evaluate the reduction on the same segment, after timing recovery.
    CHECK(r.rawEvmPercent>3*r.evmPercent);
    CHECK(r.evmPercent<5);
    CHECK(r.bits.size()==2*r.symbols.size());
    auto bits=r.bits;
    bits[2]^=1;bits[5]^=1;bits[24]^=1;
    auto error=compareBits(bits,r.bits,16);
    CHECK(error.failed==2);
    CHECK(error.errors==3);
    CHECK(error.frames==r.bits.size()/16);
    CHECK(!compareBits("10a","101",2).bits);
}

TEST_CASE("Noise, an unmodulated carrier and invalid IQ cannot produce locked VSA results","[vsa-reject]") {
    std::vector<cf32> data(16384);
    CHECK(analyzeVector(data,48000,{}).state==VectorResult::State::NoSignal);
    for (std::size_t i=0;i<data.size();++i) data[i]=oscillator(251.,i/48000.);
    CHECK(analyzeVector(data,48000,{VectorMode::Qpsk,6000}).state!=VectorResult::State::Locked);
    std::mt19937 random(771);
    std::normal_distribution<float> n;
    for (auto& z:data) z={n(random),n(random)};
    CHECK(analyzeVector(data,48000,{}).state!=VectorResult::State::Locked);
    CHECK(analyzeVector(data,48000,{VectorMode::Qam64,4800}).state!=VectorResult::State::Locked);
    data[1]={NAN,0};
    CHECK(analyzeVector(data,48000,{}).state==VectorResult::State::NoSignal);
}

TEST_CASE("Guarded CA-CFAR follows a local floor, merges neighbors and stops at a gap","[cfar]") {
    SpectrumEvents monitor({12,3,2,1e-5,.05});
    SpectrumFrame f;
    f.fftSize=1024;f.sampleRate=102400;f.centerFrequency=101e6;
    f.sampleEnd=1024;
    f.db.assign(1024,-140);
    f.rawDb.assign(1024,-65);
    std::fill_n(f.rawDb.begin(),512,-92.f);
    f.rawDb[80]=f.rawDb[81]=-74; // local SNR 18 dB
    f.rawDb[700]=-58;           // SNR 7 dB does not pass the same test
    monitor.observe(f,1500);
    REQUIRE(monitor.live().size()==1);
    CHECK(monitor.live()[0].widthHz==200);
    CHECK(std::abs(monitor.live()[0].snrDb-18)<.05);
    f.sampleStart+=512;f.sampleEnd+=512;f.rawDb[81]=-70;
    monitor.observe(f,1505);
    REQUIRE(monitor.live()[0].observed==1536);
    f.sampleStart+=512;f.sampleEnd+=512;f.gapBefore=true;
    monitor.observe(f,1510);
    monitor.finish();
    auto final=monitor.drain();
    REQUIRE(final.size()==1);
    CHECK(final[0].hits==2);
    CHECK(final[0].peakDb==-70);
    CHECK(final[0].ended);
    CHECK(final[0].utcMs==1500);
    CHECK(final[0].peakHz==101e6+(81.-512)*100);
    CHECK(std::abs(final[0].seconds()-.015)<1e-12);
}

TEST_CASE("CFAR renews the training sum after a high dynamic range blocker","[instrument-edges]") {
    SpectrumEvents monitor({12,3,1,1.e-5,.1});
    SpectrumFrame f;
    f.fftSize=512;f.sampleRate=51200;f.centerFrequency=90e6;
    f.sampleEnd=f.fftSize;f.rawDb.assign(f.fftSize,-170);
    f.rawDb[65]=0;
    f.rawDb[81]=-152;
    monitor.observe(f,1);
    REQUIRE(monitor.live().size()==2);
    CHECK(std::abs(monitor.live()[1].snrDb-18)<.001);
}

TEST_CASE("A ten hertz span keeps usable resolution with coarse RBW and non-binary decimation","[instrument-edges]") {
    ZoomSettings settings{0,10,1000,0};
    ZoomDdc ddc(44100,0,settings);
    const auto p=ddc.parameters();
    CHECK(p.rbwHz()<=settings.spanHz/32);
    std::vector<cf32> input(441000,cf32(1,0));
    const auto y=ddc.process(input);
    REQUIRE(y.size()>=p.size);
    auto trace=ZoomSpectrum().measure(y.last(p.size),p.rate,y.size(),settings);
    CHECK(trace.db.size()>32);
    CHECK(trace.lastHz-trace.firstHz>9);
    CHECK(std::abs(trace.peakHz)<.01);
    CHECK(std::abs(trace.peakDb)<.02);
}

TEST_CASE("OFDM recovers symbol origin, fractional CFO and signed bins from an unaligned record","[ofdm]") {
    constexpr int n=128,cp=16,period=n+cp;
    const auto rate=48000.;
    constexpr double cfo=-97.5;
    std::vector<cf32> data(57);
    std::mt19937 rng(3331);
    std::normal_distribution<float> normal(0,.0002f);
    Fft fft(n);
    while (data.size()<ChannelProbe::ofdmSize) {
        for (int bin=0;bin<n;++bin) {
            const auto symbol=cf32(float(rng()%2 ? 1 : -1),float(rng()%2 ? 1 : -1))*.015f;
            fft.input()[bin]=(bin==0 || (bin>=42 && bin<n-42)) ? cf32{} : std::conj(symbol);
        }
        const auto* wave=fft.executePrepared();
        for (int i=-cp;i<n;++i) data.push_back(std::conj(wave[(i+n)%n])*oscillator(cfo,data.size()/rate)+cf32(normal(rng),normal(rng)));
    }
    data.resize(ChannelProbe::ofdmSize);
    const auto r=analyzeOfdm(data,rate);
    REQUIRE(r.useful==n);
    CHECK(r.prefix==cp);
    CHECK(r.first==57);
    CHECK(std::abs(r.offsetHz-cfo)<.1);
    CHECK(r.correlation>.999);
    CHECK(r.symbols==int(data.size()-57)/period);
    CHECK(r.grid.size()==r.symbols*n);
    CHECK(r.carriersDb[n/2]<-82);
    CHECK(std::abs(r.carriersDb[n/2-42]-10*std::log10(.015*.015*2))<.01);
    CHECK(std::abs(r.cyclicHz-rate/period)<r.cycleStep);
    CHECK(!analyzeOfdm(data,rate,{256,4,0}).locked());
    CHECK(!analyzeOfdm(data,rate,{32,32,0}).locked());
}

TEST_CASE("Cyclic power reveals periodic AM and refuses a carrier-only OFDM lock","[cyclic-power]") {
    std::vector<cf32> data(32768);
    for (std::size_t i=0;i<data.size();++i)
        data[i]=oscillator(3456,i/48000.)*float(.5+.25*std::cos(kTwoPi*750*i/48000.));
    const auto r=analyzeOfdm(data,48000,{0,0,0});
    CHECK_FALSE(r.locked());
    CHECK(r.cyclicHz==750.);
    CHECK(std::abs(r.cyclicDb-20*std::log10(4./9))<.01);
    for (std::size_t i=0;i<data.size();++i) data[i]=oscillator(-600,i/48000.);
    CHECK_FALSE(analyzeOfdm(data,48000).locked());
    data[47]={NAN,0};
    CHECK(analyzeOfdm(data,48000).cyclicDbTrace.empty());
}

TEST_CASE("Zoom resolves a coherent carrier and normalizes integrated SSB phase modulation","[phase-noise]") {
    constexpr double rate=8192;
    std::vector<cf32> raw(8192);
    for (std::size_t k=0;k<raw.size();++k) {
        const auto t=k/rate;
        raw[k]=.35f*oscillator(-759.22,t)*cf32(std::polar(1.,.01*std::sin(kTwoPi*125*t)));
    }
    ZoomSettings z{0,5500,2,0,Detector::Peak,ZoomMeasurement::Carrier};
    const auto r=ZoomSpectrum().measure(raw,rate,raw.size(),z);
    REQUIRE(r.carrier.fraction>.999);
    CHECK(std::abs(r.carrier.tone.hz+759.22)<1.e-5);
    CHECK(std::abs(r.carrier.tone.levelDb()-20*std::log10(.35))<.001);
    REQUIRE(r.carrier.ssb.size()>128);
    double power=0;
    for (int k=121;k<=129;++k) power+=std::pow(10.,r.carrier.ssb[k-4]*.1);
    CHECK(std::abs(10*std::log10(power)-20*std::log10(.005))<.01);
    for (auto& v:raw) v*=0;
    CHECK(ZoomSpectrum().measure(raw,rate,raw.size(),z).carrier.fraction==0);
}

TEST_CASE("Complex IM3 uses signed IF offsets and noise density integrates in linear power","[rf-pair]") {
    constexpr double rate=8192;
    std::vector<cf32> raw(8192);
    for (std::size_t k=0;k<raw.size();++k) {
        const auto t=k/rate;
        raw[k]=.25f*(oscillator(-289.33,t)+oscillator(421.17,t)+
            .01f*oscillator(-999.83,t)+.002f*oscillator(1131.67,t));
    }
    ZoomSettings z{0,5000,2,0,Detector::Peak,ZoomMeasurement::TwoTone};
    const auto r=ZoomSpectrum().measure(raw,rate,raw.size(),z);
    REQUIRE(r.intermod.state==measurement::Intermodulation::State::Measured);
    CHECK(std::abs(r.intermod.lowerDbc+40)<.01);
    CHECK(std::abs(r.intermod.upperDbc-20*std::log10(.002))<.01);
    CHECK(measurement::carrier(raw,rate,-289.,5000).ssb.empty());
    z.measurement=ZoomMeasurement::Noise;
    z.spanHz=rate;
    std::mt19937 rng(449);
    std::normal_distribution<float> noise(0,.1f);
    for (auto& v:raw) v={noise(rng),noise(rng)};
    const auto spectrum=ZoomSpectrum().measure(raw,rate,raw.size(),z);
    REQUIRE(spectrum.densityDbHz);
    CHECK(std::abs(*spectrum.densityDbHz-10*std::log10(.02/rate))<.25);
}

TEST_CASE("Adjacent-channel ratios use independent spacing and mean linear power","[acpr]") {
    SpectrumFrame f;
    f.fftSize=1024;f.sampleRate=102400;f.sampleEnd=1024;f.enbwHz=100;
    f.db.assign(1024,-180);
    f.db[512]=-10; f.db[512+200]=-30;f.db[512-200]=-42;
    SpectrumDensity measured({0,10000,-50,-80,3,20000,8000});
    measured.observe(f);
    f.db[512]=-20;
    f.sampleStart=1024; f.sampleEnd=2048;
    measured.observe(f);
    const auto s=measured.snapshot();
    CHECK(std::abs(s.meanPower-.055)<1e-9);
    CHECK(std::abs(10*std::log10(s.meanUpper/s.meanPower)-10*std::log10(.001/.055))<1e-5);
    SpectrumDensity overlapping({0,10000,-50,-80,3,8000,8000});
    overlapping.observe(f);
    REQUIRE_FALSE(overlapping.snapshot().lowerValid);
    REQUIRE_FALSE(overlapping.snapshot().upperValid);
}

TEST_CASE("Variable analysis banks preserve positive and negative residual phase through uneven blocks","[variable-pfb]") {
    for (const int m:{16,32,64,128,256}) for (const int os:{1,2}) {
        AnalysisBank bank(m,os);
        CAPTURE(m,os);
        std::vector<cf32> iq(100*m);
        for (std::size_t i=0;i<iq.size();++i)
            iq[i]=.7f*oscillator(3.025,i/double(m))+.25f*oscillator(-5.,i/double(m));
        cf32 last{};
        int rows=0;
        double maxError=0,phaseError=0;
        const auto consume=[&](auto bins) {
            ++rows;
            if (rows>24*os) {
                maxError=std::max({maxError,std::abs(std::abs(bins[3])-.7),std::abs(std::abs(bins[m-5])-.25)});
                phaseError=std::max(phaseError,std::abs(std::arg(bins[3]*std::conj(last))-kTwoPi*.025/os));
            }
            last=bins[3];
        };
        for (std::size_t i=0;i<iq.size();i+=193)
            bank.process(std::span(iq).subspan(i,std::min<std::size_t>(193,iq.size()-i)),consume);
        CHECK(rows==100*os);
        CHECK(maxError<.002);
        CHECK(phaseError<.001);
    }
    const std::array<BankChannel,4> edge{{{23000,4000},{-23000,4000},{72000,4000},{-72000,4000}}};
    const auto plan=AnalysisBank::select(768000,edge);
    CHECK(plan.oversampling==2);
    CHECK(plan.eligible==4);
    CHECK(!AnalysisBank::select(768000,std::span(edge).first(3)).bins);
    CHECK(AnalysisBank::channelBin(23000,4000,768000,16,1)<0);
    CHECK(AnalysisBank::channelBin(22000,18000,768000,16,2)<0);
}
