#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "analysis/AnalysisEngine.h"
#include "analysis/Alignment.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>

using namespace sdrx;
using namespace sdrx::audio;
using Catch::Approx;

namespace {
float sine(double hz, std::size_t sampleIndex) {
    return float(std::sin(kTwoPi*hz*double(sampleIndex)/kAudioSampleRate));
}

struct Fixture {
    Settings settings;
    AnalysisEngine engine;
    std::uint64_t cursor = 0;
    FramePtr last;
    Line line;
    unsigned rows = 0, breaks = 0;

    explicit Fixture(Settings s = {}) : settings(s), engine(s) {}
    template<class Signal>
    void feed(std::size_t frames, Signal signal, int delay = 0,
              Boundary boundary = Boundary::None, bool overload = false) {
        while (frames) {
            Packet p;
            p.frames = unsigned(std::min(frames, std::size_t(113))); // deliberately unaligned
            p.first = cursor;
            p.token = 7;
            p.delay = delay;
            p.boundary = std::exchange(boundary, Boundary::None);
            p.overloaded = overload;
            for (unsigned i = 0; i < p.frames; ++i) {
                const auto [y, x] = signal(cursor++);
                p.signal[i] = y;
                p.reference[i] = x;
            }
            engine.push(p, [this](FramePtr f, Line r) {
                last = std::move(f);
                if (last) ++rows;
                else ++breaks;
                line = std::move(r);
            });
            frames -= p.frames;
        }
    }
};

auto mono(double frequency, float amplitude = .5f) {
    return [=](std::size_t i) {
        const auto v = amplitude*sine(frequency, i);
        return std::pair{Stereo{v,v}, Stereo{}};
    };
}
}

TEST_CASE("An aligned stereo reference stays on the left meter and the right channel retains its gain","[split-input]") {
    Settings s;
    s.input.reference=Tap::Demodulated;
    s.referenceOnLeft=true;
    s.component=Component::Right;
    s.trace=Trace::Transfer;
    s.retainAudio=true;
    Fixture f(s);
    f.feed(16384,[](std::size_t n) {
        const auto x=.4f*sine(1500,n);
        const auto r=n>=4 ? -.1f*sine(1500,n-4) : 0.f;
        return std::pair{Stereo{x,r},Stereo{x,x}};
    },4);
    REQUIRE(f.last);
    REQUIRE(f.last->levels.correlation==Approx(-1).margin(.0001));
    CHECK(f.last->levels.balanceDb==Approx(-12.0412).margin(.002));
    CHECK(f.last->relativeDb==Approx(-12.0412).margin(.002));
    REQUIRE(!f.line.pcm.empty());
    CHECK(f.line.pcm[17].left==Approx(-4*f.line.pcm[17].right).margin(.00001));
    CHECK(f.last->peakHz==Approx(1500).margin(.01));
}

TEST_CASE("Real two-tone IM3 fits non-bin frequencies, reports both sides and rejects harmonic coincidences","[audio-imd]") {
    using State=measurement::Intermodulation::State;
    Settings s;
    s.sampleRate=96000;
    s.fftSize=8192;
    s.imdFirstHz=1300;
    s.imdSecondHz=1800;
    Fixture f(s);
    f.feed(12288,[](std::size_t i) {
        const auto t=kTwoPi*i/96000.;
        const auto y=float(.25*std::cos(1301.25*t)+.2*std::sin(1798.75*t)+
            .0025*std::cos(803.75*t)+.0002*std::sin(2296.25*t));
        return std::pair{Stereo{y,y},Stereo{}};
    });
    REQUIRE(f.last);
    const auto& r=f.last->intermod;
    REQUIRE(r.state==State::Measured);
    CHECK(r.first.hz==Approx(1301.25).margin(.001));
    CHECK(r.second.hz==Approx(1798.75).margin(.001));
    CHECK(r.lowerDbc==Approx(-40).margin(.02));
    CHECK(r.upperDbc==Approx(-60).margin(.04));
    CHECK(r.imdPercent==Approx(100*std::sqrt((.0025*.0025+.0002*.0002)/(.25*.25+.2*.2))).margin(.001));
    const std::vector<float> silence(4096);
    CHECK(measurement::twoTones(silence,48000,800,1200,false).state==State::Resolution);
    CHECK(measurement::twoTones(silence,48000,1300,1800,false).state==State::Missing);
    CHECK(measurement::twoTones(silence,48000,1300,1800,true).state==State::Clipped);
}

TEST_CASE("Fractional correlation compensates both directions and rejects ambiguous repeated peaks","[auto-delay]") {
    Settings s;
    s.input.reference=Tap::Demodulated;
    s.autoAlign=true;
    s.trace=Trace::Transfer;
    s.fftSize=8192;
    std::minstd_rand rng(593);
    std::normal_distribution<float> normal(0,.15f);
    std::vector<float> noise(60000);
    for (auto& v:noise) v=normal(rng);
    for (double delay:{-31.25,127.5}) {
        Fixture f(s);
        f.feed(50000,[&](std::size_t i){
            // Independent, longer sinc interpolation of a random source.
            const double t=double(i)+300-delay;
            double y=0;
            for (int k=int(t)-50;k<=int(t)+50;++k) {
                const double d=k-t;
                y+=std::sin(kPi*d)/(kPi*d)*(.5+.5*std::cos(kPi*d/51))*noise[k];
            }
            return std::pair{Stereo{float(y*.5),float(y*.5)},Stereo{noise[i+300],noise[i+300]}};
        });
        REQUIRE(f.last);
        const auto& v=*f.last;
        CAPTURE(delay,v.appliedDelay,v.delayConfidence);
        CHECK(v.autoAligned);
        CHECK(v.appliedDelay==Approx(delay).margin(.012));
        CHECK(v.coherence.at(800)>.995);
        CHECK(v.phaseDeg.at(800)==Approx(0).margin(1));
        CHECK(v.auxiliary.at(800)==Approx(-6.02).margin(.05));
        REQUIRE(v.impulse.size()==8192);
        CHECK(std::distance(v.impulse.begin(),std::max_element(v.impulse.begin(),v.impulse.end()))==4096);
        f.feed(16384,[](std::size_t i) {
            const auto u=.5f*sine(1000,i);
            return std::pair{Stereo{u,u},Stereo{u,u}};
        },12,Boundary::SourceGap);
        REQUIRE(f.last);
        CHECK_FALSE(f.last->autoAligned);
        CHECK(f.last->appliedDelay==12);
        CHECK(f.last->impulse.empty());
    }
}

TEST_CASE("H1 impulse and group delay retain the sign and scale of an uncompensated filter","[group-delay]") {
    Settings s;
    s.sampleRate=96000;
    s.input.reference=Tap::Demodulated;
    s.trace=Trace::Transfer;
    std::mt19937 rng(3714);
    std::normal_distribution<float> n(0,.25f);
    std::vector<float> data(40012);
    for (auto& v:data) v=n(rng);
    Fixture f(s);
    f.feed(40000,[&](std::size_t i) {
        return std::pair{Stereo{data[i]*.5f,0},Stereo{data[i+12],0}};
    });
    REQUIRE(f.last);
    const auto& v=*f.last;
    REQUIRE(v.impulse.size()==s.fftSize);
    CHECK(v.impulse[2048+12]==Approx(.5).margin(.003));
    std::vector<float> group(v.groupDelayMs.begin()+1,v.groupDelayMs.end()-1);
    std::sort(group.begin(),group.end());
    CHECK(group[group.size()/2]==Approx(.125).margin(.003));
    CHECK_FALSE(std::isfinite(v.groupDelayMs.front()));
}

TEST_CASE("Native clocks drive frequency, THD, filter, scope and clip timing","[native-clock]") {
    for (auto rate:{44100u,96000u,192000u}) {
        CAPTURE(rate);
        Settings s;
        s.sampleRate=rate;s.testHz=998;s.retainAudio=true;
        Fixture f(s);
        f.feed(rate/3,[=](std::size_t i){
            const auto p=kTwoPi*998*i/rate;
            const auto v=float(.3*std::sin(p)+.003*std::sin(2*p));
            return std::pair{Stereo{v,v},Stereo{}};
        });
        REQUIRE(f.last);
        CHECK(f.last->binHz==Approx(rate/4096.));
        CHECK(f.last->tone.state==ToneState::Locked);
        CHECK(f.last->tone.frequencyHz==Approx(998).margin(.02));
        CHECK(f.last->tone.harmonicsDbc[0]==Approx(-40).margin(.1));
        CHECK(f.last->waveform.size()==rate/5);
        CHECK(f.line.pcm.size()==s.lineHop());
        CHECK(f.rows<=17);
        MeasurementFilter notch({FilterMode::Notch,180,3300,998,100},rate);
        double maximum=0;
        for (unsigned i=0;i<rate/8;++i) {
            const auto y=notch.process({float(std::sin(kTwoPi*998*i/rate)),0});
            if (i>rate/10) maximum=std::max(maximum,std::abs(double(y.left)));
        }
        CHECK(maximum<1e-4);
    }
}

TEST_CASE("Intersample peak and short-term loudness distribution are independent of display cadence","[true-peak]") {
    LoudnessMeter meter(48000);
    for (int i=0;i<48000*10;++i) {
        const auto y=float((i<5*48000 ? .2 : .8)*std::sin(kPi*.5*i+kPi*.25));
        meter.add({y,y});
    }
    auto result=meter.read();
    CHECK(result.truePeakDb==Approx(20*std::log10(.8)).margin(.25));
    CHECK(result.rangeLu==Approx(12.04).margin(.15));
}

TEST_CASE("FFT coherent gain, PSD power, ENBW and peak hold use the same PCM clock", "[audio]") {
    for (auto window : {WindowType::Rectangular, WindowType::Hann, WindowType::BlackmanHarris,
                        WindowType::FlatTop, WindowType::Hamming, WindowType::Blackman, WindowType::Nuttall}) {
        CAPTURE(int(window));
        Settings s;
        s.window = window;
        Fixture f(s);
        f.feed(4096, mono(1500));
        REQUIRE(f.last);
        CHECK(f.last->peakHz == Approx(1500).margin(.05));
        CHECK(f.last->spectrum[128] == Approx(-6.0206).margin(.002));
        CHECK(f.last->levels.left.rmsDb == Approx(-9.0309).margin(.001));
        CHECK(f.last->levels.right.peakDb == Approx(-6.0206).margin(.001));
        CHECK(f.last->levels.left.peakToPeak == Approx(1.));
        CHECK(f.last->levels.correlation == Approx(1.));
        CHECK(f.last->tone.state == ToneState::Off);
        CHECK(f.last->end == 4096);
        f.feed(2048*10, mono(1500, .05f));
        CHECK(f.last->averages == 8);
        CHECK(f.last->spectrum[128] == Approx(-26.0206).margin(.003));
        CHECK(f.last->hold[128] == Approx(-6.0206).margin(.003));
        f.engine.clearHold();
        f.feed(2048, mono(1500, .05f));
        CHECK(f.last->hold[128] == Approx(-26.0206).margin(.003));

        s.density = true;
        Fixture psd(s);
        psd.feed(8192, mono(1500));
        const auto& frame = *psd.last;
        double energy = 0;
        for (auto db : frame.spectrum) energy += std::pow(10., db/10.)*frame.binHz;
        CHECK(energy == Approx(.125).margin(.00001));
        CHECK(frame.averages == 3);
        CHECK(frame.spectrum[128] == Approx(10.*std::log10(.125/frame.enbwHz)).margin(.001));
        if (window == WindowType::Hann) CHECK(frame.enbwHz == Approx(1.5*48000/4095.).margin(.0001));
    }
}

TEST_CASE("Welch averages power, with single-sided DC and Nyquist factors", "[audio]") {
    Settings s;
    s.window = WindowType::Rectangular;
    s.density = true;
    s.averages = 2;
    Fixture f(s);
    f.feed(6144, [](std::size_t i) {
        float v = i < 4096 ? 1.f : -1.f;
        return std::pair{Stereo{v,v}, Stereo{}};
    });
    CHECK(f.last->spectrum[0] == Approx(10*std::log10(.5/f.last->binHz)).margin(.001));
    CHECK(f.line.bins[0] < -170);
    f.feed(8192, [](std::size_t i) {
        float v = i%2 ? 1.f : -1.f;
        return std::pair{Stereo{v,v}, Stereo{}};
    });
    CHECK(f.last->spectrum.back() == Approx(10*std::log10(1./f.last->binHz)).margin(.001));
    CHECK(f.last->levels.clipped);
}

TEST_CASE("Stereo phase, time-domain edge search and quiet-channel handling", "[audio]") {
    std::vector<Stereo> samples;
    for (int i = 0; i < 960; ++i) samples.push_back({sine(1000,i), -.5f*sine(1000,i)});
    const auto levels = measureLevels(samples, Component::Mid);
    CHECK(levels.balanceDb == Approx(-6.0206).margin(.001));
    CHECK(levels.correlation == Approx(-1.));
    CHECK(levels.selected.peakDb == Approx(-12.0412).margin(.001));
    for (auto edge : {Edge::Rising, Edge::Falling}) {
        const auto view = scopeWindow(samples, 480, edge, Component::Right, .2f);
        REQUIRE(view.triggered);
        REQUIRE(view.preTrigger == 120);
        const auto crossing = view.first + view.preTrigger;
        CHECK((samples[crossing-1].right < .2f) == (edge == Edge::Rising));
        CHECK((samples[crossing].right >= .2f) == (edge == Edge::Rising));
        CHECK(view.first + view.count <= samples.size());
    }
    CHECK_FALSE(scopeWindow(samples, 300, Edge::Rising, Component::Right, .6f).triggered);
    CHECK(scopeWindow(samples, 480, Edge::Free, Component::Left, 0).first == 480);
    std::fill(samples.begin(), samples.end(), Stereo{});
    CHECK(std::isnan(measureLevels(samples, Component::Left).correlation));
    CHECK(std::isnan(measureLevels(samples, Component::Left).balanceDb));
}

TEST_CASE("Explicit off-bin single-tone test separates harmonics and in-band noise", "[audio]") {
    Settings s;
    s.testHz = 1000;
    s.fftSize = 8192;
    Fixture f(s);
    std::mt19937 rng(44);
    std::normal_distribution<float> noise(0, .0005f);
    f.feed(40960, [&](std::size_t i) {
        const float y = .5f*sine(1000.27,i) + .005f*sine(2000.54,i) + .0025f*sine(3000.81,i) + noise(rng);
        return std::pair{Stereo{y,y}, Stereo{}};
    });
    const auto& t = f.last->tone;
    REQUIRE(t.state == ToneState::Locked);
    CHECK(t.frequencyHz == Approx(1000.27).margin(.003));
    CHECK(t.thdPercent == Approx(std::sqrt(1.25)).margin(.008));
    CHECK(t.snrDb == Approx(10*std::log10(.125/(.0005*.0005*19980/24000))).margin(.65));
    CHECK(t.thdnPercent == Approx(1.125).margin(.01));
    CHECK(t.sinadDb == Approx(38.97).margin(.15));
    CHECK(t.lastHarmonic == 10);
    f.feed(16384, mono(1100));
    CHECK(f.last->tone.state == ToneState::NoTone);
    f.feed(16384, mono(1000, 1.1f));
    CHECK(f.last->tone.state == ToneState::Clipped);
    f.feed(16384, [](std::size_t i) {
        const float y = .4f*sine(1000,i)+.21f*sine(2112,i);
        return std::pair{Stereo{y,y}, Stereo{}};
    });
    CHECK(f.last->tone.state == ToneState::Impure);
    f.feed(16384, mono(1000), 0, Boundary::None, true);
    CHECK(f.last->tone.state == ToneState::Clipped);
    f.feed(16384, mono(1000,0));
    CHECK(f.last->tone.state == ToneState::NoTone);
    f.feed(8192, mono(1000), 0, Boundary::SourceGap);
    CHECK(f.last->tone.state == ToneState::Unstable);
    CHECK(std::isnan(f.last->tone.snrDb));
    s.fftSize = 1024;
    Fixture low(s);
    low.feed(8192, mono(1000));
    CHECK(low.last->tone.state == ToneState::Resolution);
}

TEST_CASE("Synchronized taps compensate algorithm latency and normalize the transfer function", "[audio]") {
    Settings s;
    s.input.reference = Tap::Demodulated;
    s.trace = Trace::Transfer;
    std::mt19937 rng(12);
    std::uniform_real_distribution<float> random(-.8f,.8f);
    std::vector<float> noise(30000);
    for (auto& v : noise) v = random(rng);
    for (int delay : {-512, 0, 512}) {
        Fixture f(s);
        f.feed(24576+std::abs(delay), [&](std::size_t i) {
            const float y = .25f*noise[i+std::max(0,-delay)];
            const float x = noise[i+std::max(0,delay)];
            return std::pair{Stereo{y,y}, Stereo{x,x}};
        }, delay);
        REQUIRE(f.last);
        CHECK(f.last->delay == delay);
        CHECK(f.last->relativeDb == Approx(-12.0412).margin(.001));
        CHECK(f.last->end == 24576+std::abs(delay));
        REQUIRE(f.last->auxiliary.size() == 2049);
        for (auto k : {1, 200, 1500}) {
            CHECK(f.last->auxiliary[k] == Approx(-12.0412).margin(.001));
            CHECK(f.last->coherence[k] == Approx(1.).margin(1.e-6));
        }
    }
}

TEST_CASE("ACF, real cepstrum and K-weighted gated stereo loudness", "[audio]") {
    Settings s;
    s.trace = Trace::Autocorrelation;
    Fixture f(s);
    f.feed(4096, mono(1000));
    const auto& acf = f.last->auxiliary;
    REQUIRE(acf.size() == 4096);
    CHECK(acf[0] == Approx(1.));
    CHECK(acf[48] == Approx(1.-48./4096.).margin(.001));
    CHECK(acf[24] == Approx(-1.+24./4096.).margin(.001));
    s.trace = Trace::Cepstrum;
    Fixture c(s);
    c.feed(4096, [](std::size_t i) {
        const float y = (i == 2000 ? 1.f : (i == 2048 ? .5f : 0.f));
        return std::pair{Stereo{y,y}, Stereo{}};
    });
    const auto& cep = c.last->auxiliary;
    REQUIRE(cep.size() == 2048);
    CHECK(cep[48] == Approx(.25).margin(.002));
    CHECK(cep[96] == Approx(-.0625).margin(.002));

    LoudnessMeter loudness;
    for (int i = 0; i < 48000*4; ++i) {
        const auto x = .1f*sine(1000,i);
        loudness.add({x,x});
        if (i == 16000) CHECK(std::isnan(loudness.read().momentary));
        if (i == 48000) CHECK(std::isnan(loudness.read().shortTerm));
    }
    CHECK(loudness.read().momentary == Approx(-20.).margin(.1));
    CHECK(loudness.read().shortTerm == Approx(-20.).margin(.1));
    CHECK(loudness.read().integrated == Approx(-20.).margin(.1));
    for (int i = 0; i < 48000*4; ++i) loudness.add({});
    CHECK(loudness.read().shortTerm < -100.);
    CHECK(loudness.read().integrated == Approx(-20.).margin(.35));
}

TEST_CASE("Analysis-only filters preserve stereo isolation and report their own transfer", "[measurement-filter]") {
    Settings s;
    s.input = {Tap::Gain,Tap::Filtered};
    s.trace = Trace::Transfer;
    s.retainAudio = true;
    s.filter.highpassHz=750;
    s.filter.lowpassHz=3000;
    s.filter.notchHz=1500;
    s.filter.widthHz=150;
    const auto stimulus=[](std::size_t i) {
        const auto v=.15f*(sine(750,i)+sine(1500,i)+sine(3000,i));
        return std::pair{Stereo{v,0},Stereo{v,0}};
    };
    for (auto mode:{FilterMode::LowPass, FilterMode::HighPass, FilterMode::BandPass, FilterMode::Notch}) {
        CAPTURE(int(mode));
        s.filter.mode=mode;
        Fixture f(s);
        f.feed(48000,stimulus);
        REQUIRE(f.last);
        const auto& frame=*f.last;
        CHECK(frame.reference[128]==Approx(20*std::log10(.15)).margin(.001));
        CHECK(frame.levels.right.peakDb < -200);
        REQUIRE(!f.line.pcm.empty());
        CHECK(f.line.pcm.back().left==frame.waveform.back().left);
        if (mode==FilterMode::Notch) {
            CHECK(frame.spectrum[128] < -120);
            CHECK(frame.auxiliary[64]>-.1);
        } else {
            const auto corner=mode==FilterMode::HighPass ? 64 : 256;
            CHECK(frame.auxiliary[corner]==Approx(-3.01).margin(.03));
            if (mode==FilterMode::LowPass) CHECK(frame.phaseDeg[256]==Approx(-90.).margin(.01));
            if (mode==FilterMode::HighPass) CHECK(frame.phaseDeg[64]==Approx(90.).margin(.01));
            if (mode==FilterMode::BandPass) CHECK(frame.auxiliary[64]==Approx(-3.01).margin(.03));
        }
        f.feed(s.fftSize,mono(0),0,Boundary::SourceGap);
        REQUIRE(f.last);
        CHECK(f.last->levels.left.peakDb < -200);
    }
    s.filter.mode=FilterMode::BandPass;
    s.filter.lowpassHz=500;
    CHECK_THROWS_AS(AnalysisEngine{s},std::invalid_argument);
    s.filter.lowpassHz=3000;
    s.testHz=1000;
    CHECK_THROWS_AS(AnalysisEngine{s},std::invalid_argument);
}

TEST_CASE("An analysis overrun cannot block or splice measurements across a gap", "[audio]") {
    AudioStream bus(2);
    const auto first = bus.subscribe({Tap::Filtered, Tap::Off, 1});
    REQUIRE(bus.subscription().token == first.token);
    std::vector<float> pcm(2000, .5f);
    bus.publish(first,pcm);
    CHECK(bus.droppedFrames() == 488);
    Packet p;
    REQUIRE(bus.read(p));
    CHECK(p.boundary == Boundary::Restart);
    REQUIRE(bus.read(p));
    CHECK(p.boundary == Boundary::None);
    bus.publish(first,pcm);
    REQUIRE(bus.read(p));
    CHECK(p.first == 1000);
    CHECK(p.boundary == Boundary::Overflow);
    bus.unsubscribe();
    CHECK_FALSE(bus.subscription());
    auto second = bus.subscribe({Tap::Filtered, Tap::Off, 1});
    CHECK(first.token != second.token);
    CHECK_FALSE(bus.read(p));
    bus.publish(second,std::span(pcm).first(48));
    REQUIRE(bus.read(p));
    CHECK(p.frames == 24);
    CHECK(p.first == 0);

    Fixture f;
    f.feed(8192, mono(1500));
    REQUIRE(f.last);
    f.cursor += 173;
    f.feed(4095, mono(2000));
    CHECK_FALSE(f.last);
    f.feed(1, mono(2000));
    REQUIRE(f.last);
    CHECK(f.last->averages == 1);
    CHECK(f.last->hold[128] < -90);
    f.feed(4096, [](std::size_t i) {
        return std::pair{Stereo{i%4096 == 100 ? float(missing) : 0.f, 0.f}, Stereo{}};
    });
    CHECK_FALSE(f.last);
    CHECK(f.breaks >= 3);
}
