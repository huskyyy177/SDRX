#include <catch2/catch_approx.hpp>
#include "dsp/Demodulator.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <random>

using namespace sdrx;
namespace {
constexpr double fs = 48000, rf = 103e6;
cf32 tone(double hz, std::size_t i, double rate = fs) {
    return std::polar(1.0f, static_cast<float>(std::remainder(kTwoPi * hz * i / rate, kTwoPi)));
}
double amplitude(const std::vector<cf32>& signal, double hz) {
    std::complex<double> sum{};
    const auto begin = signal.size() / 2;
    for (auto i = begin; i < signal.size(); ++i) sum += std::complex<double>(signal[i] * std::conj(tone(hz, i)));
    return std::abs(sum) / (signal.size() - begin);
}
void run(IfProcessor& stage, std::vector<cf32>& signal) {
    for (std::size_t i = 0; i < signal.size(); i += 691)
        stage.process(signal.data()+i, std::min<std::size_t>(691, signal.size()-i));
}
double at(const ProbeSpectrum& spec, double hz) {
    return spec.db.at(static_cast<std::size_t>(std::llround((hz - spec.firstHz) / spec.binHz)));
}
}

TEST_CASE("Complex IF notches honor signed frequencies, RF tracking, mirror and depth", "[signal-tools][if]") {
    IfProcessor stage;
    IfSettings s;
    s.notchEnabled = true; s.notchCount = 2;
    s.notches[0] = {-2000, 100, 40}; s.notches[1] = {4000, 100, 60};
    SECTION("absolute RF uses the actual tuned center") { s.track = false; for (std::size_t i=0;i<2;++i) s.notches[i].frequencyHz += rf; }
    SECTION("mirrored rejection also removes the opposite sideband") { s.asymmetric = false; }
    SECTION("asymmetric rejection preserves the opposite sideband") {}
    // Internal SSB centering is not part of the operator's frequency coordinate.
    constexpr double shift = 1500;
    stage.configure(s, fs, rf, shift, CochannelMode::None);
    std::vector<cf32> signal(48000);
    for (std::size_t i=0;i<signal.size();++i)
        signal[i] = tone(-2000-shift,i) + tone(4000-shift,i) + tone(2000-shift,i);
    run(stage, signal);
    REQUIRE(amplitude(signal, -2000-shift) < .011);
    REQUIRE(amplitude(signal, 4000-shift) < .0011);
    if (s.asymmetric) REQUIRE(amplitude(signal, 2000-shift) > .98);
    else REQUIRE(amplitude(signal, 2000-shift) < .011);
}
TEST_CASE("Asymmetric IF passband filters the selected side and leaves the default bypass exact", "[signal-tools][if]") {
    std::vector<cf32> input(48000);
    for (std::size_t i=0;i<input.size();++i) input[i]=tone(2000,i)+tone(-2000,i);
    IfProcessor stage; IfSettings s;
    stage.configure(s,fs,rf,0,CochannelMode::None);
    auto bypass=input; run(stage,bypass); REQUIRE(bypass==input);
    s.passbandEnabled=true; s.lowHz=1000; s.highHz=3000;
    stage.configure(s,fs,rf,0,CochannelMode::None); run(stage,input);
    REQUIRE(amplitude(input,2000)>.99);
    REQUIRE(amplitude(input,-2000)<.004);
}
TEST_CASE("IF spectral reduction attenuates noise while preserving a complex carrier", "[signal-tools][if]") {
    IfSettings s; s.nrEnabled=true; s.nrThresholdDb=-40;
    IfProcessor stage; stage.configure(s,fs,rf,0,CochannelMode::None);
    std::mt19937 rng(29); std::normal_distribution<float> noise(0,.018f);
    std::vector<cf32> signal(48000);
    for (std::size_t i=0;i<signal.size();++i) signal[i]=0.4f*tone(-3000,i)+cf32(noise(rng),noise(rng));
    run(stage,signal);
    REQUIRE(amplitude(signal,-3000)>.393);
    double residual=0;
    for (std::size_t i=24000;i<signal.size();++i) residual+=std::norm(signal[i]-.4f*tone(-3000,i-512));
    REQUIRE(residual/24000<.00006);
}
TEST_CASE("IF impulse blanker holds short spikes but admits a sustained level change", "[signal-tools][if]") {
    IfSettings s; s.blankerEnabled=true; s.blankerDb=8; s.pulseUs=42; s.windowMs=50;
    IfProcessor stage; stage.configure(s,fs,rf,0,CochannelMode::None);
    std::vector<cf32> signal(2000,cf32(.1f)); signal[500]=cf32(4,2);
    std::fill(signal.begin()+1500,signal.end(),cf32(.8f)); run(stage,signal);
    REQUIRE(signal[500]==cf32(.1f)); REQUIRE(signal[1500]==cf32(.1f)); REQUIRE(signal[1504]==cf32(.8f));
}
TEST_CASE("AM coherent subtraction removes modulation and optionally the carrier", "[signal-tools][if]") {
    IfSettings s; s.amEnabled=true; s.amCarrierHz=2800; s.amIfHz=200; s.amBandwidthHz=3600;
    double offset=3000;
    SECTION("manual carrier") {}
    SECTION("auto tracking includes a drifting carrier") { s.amAuto=true; offset+=65; }
    SECTION("carrier preservation removes sidebands only") { s.removeCarrier=false; }
    IfProcessor stage; stage.configure(s,fs,rf,0,CochannelMode::Am);
    std::vector<cf32> signal(48000);
    for (std::size_t i=0;i<signal.size();++i)
        signal[i]=tone(offset,i)*(.5f+.2f*tone(600,i).real())+.1f*tone(-3400,i);
    run(stage,signal);
    REQUIRE(amplitude(signal,-3400)>.095);
    REQUIRE(amplitude(signal,offset+600)<.018);
    if (s.removeCarrier) REQUIRE(amplitude(signal,offset)<.035);
    else REQUIRE(amplitude(signal,offset)>.47);
}
TEST_CASE("FM constant-envelope cancellation suppresses a modulated interferer at the selected offset", "[signal-tools][if]") {
    IfSettings s; s.fmEnabled=true; s.fmCarrierHz=2700; s.fmIfHz=300; s.fmBandwidthHz=5200; s.fmSensitivity=100;
    IfProcessor stage; stage.configure(s,fs,rf,0,CochannelMode::Fm);
    std::vector<cf32> signal(48000);
    for (std::size_t i=0;i<signal.size();++i) signal[i]=.6f*tone(3000,i)*std::polar(1.f,.9f*tone(500,i).imag())+.08f*tone(-4000,i);
    run(stage,signal);
    REQUIRE(amplitude(signal,-4000)>.075);
    REQUIRE(amplitude(signal,3000)<.028);
    REQUIRE(amplitude(signal,3500)<.028);
}
TEST_CASE("Fine tuner resolves signed sub-Hz offsets after antialiased decimation", "[signal-tools][probe]") {
    ChannelProbe probe; probe.request(tapBit(ProbeTap::Fine));
    constexpr double shift=1500, hz=-7.33;
    const ProbeFormat format{fs,rf,10000,shift,0};
    std::vector<cf32> block(733);
    for (std::size_t start=0;start<fs*3;start+=block.size()) {
        for (std::size_t i=0;i<block.size();++i) block[i]=.4f*tone(hz-shift,start+i)+tone(3200-shift,start+i);
        probe.beginBlock(format); probe.fine(block.data(),block.size());
    }
    const auto reading=probe.take(ProbeTap::Fine);
    REQUIRE(reading.samples.size()==ChannelProbe::fineSize);
    const auto spectrum=ProbeTransform(ChannelProbe::fineSize).measure(reading,ProbeTap::Fine);
    REQUIRE(std::abs(spectrum.peakHz-hz)<.04);
    REQUIRE(spectrum.binHz<1);
    REQUIRE(spectrum.firstHz >= -30);
    probe.request(0); probe.beginBlock(format);
    REQUIRE_FALSE(probe.wants(ProbeTap::Fine));
    REQUIRE(probe.take(ProbeTap::Fine).samples.empty());
}
TEST_CASE("Input IF SNR measures bandwidth-scaled noise and refuses missing reference bins", "[signal-tools][probe]") {
    std::mt19937 rng(117); std::normal_distribution<float> noise(0,.05f);
    ProbeReading reading; reading.rate=fs; reading.format={fs,rf,12000,0,0}; reading.samples.resize(ChannelProbe::fftSize);
    ProbeTransform transform(ChannelProbe::fftSize);
    double average=0;
    for (int j=0;j<12;++j) {
        for (std::size_t i=0;i<reading.samples.size();++i) reading.samples[i]=.12f*tone(1500,i)+cf32(noise(rng),noise(rng));
        const auto spec=transform.measure(reading,ProbeTap::InputIf); REQUIRE(spec.snrValid); average+=spec.snrDb;
    }
    const double expectation=10*std::log10(.12*.12/(2*.05*.05*12000/fs));
    REQUIRE(std::abs(average/12-expectation)<1.0);
    reading.format.bandwidth=fs*.98;
    REQUIRE_FALSE(transform.measure(reading,ProbeTap::InputIf).snrValid);
}
TEST_CASE("Demodulator probes separate pre/post IF, 48 kHz audio and undecoded WFM multiplex", "[signal-tools][probe]") {
    DemodParams p; p.offsetHz=0; p.tunedHz=rf; p.squelchEnabled=false; p.deemphasis=false;
    double rate=fs; p.mode=DemodMode::Raw; p.bandwidthHz=18000;
    SECTION("RAW sees an IF notch and supplies no audio or MPX probe") {
        p.ifSettings.notchEnabled=true; p.ifSettings.notchCount=1; p.ifSettings.notches[0]={-3000,120,60};
    }
    SECTION("WFM exposes real 19 kHz pilot and 57 kHz subcarrier before audio decoding") {
        rate=192000; p.mode=DemodMode::Wfm; p.bandwidthHz=160000;
    }
    Demodulator receiver(rate,p); auto& probe=receiver.probe();
    const unsigned mask=tapBit(ProbeTap::FilteredIf)|tapBit(ProbeTap::ProcessedIf)|tapBit(ProbeTap::Mpx)|tapBit(ProbeTap::Audio);
    probe.request(mask,ProbeTap::ProcessedIf);
    std::vector<cf32> block(521); std::vector<float> audio;
    double phase=0; std::size_t fed=0;
    for (;fed<rate*.6;fed+=block.size()) {
        for (std::size_t i=0;i<block.size();++i) {
            const auto n=fed+i;
            if (p.mode==DemodMode::Raw) block[i]=.5f*tone(-3000,n)+.1f*tone(1500,n);
            else {
                const double mpx=.15*tone(1500,n,rate).real()+.1*tone(19000,n,rate).real()+.05*tone(57000,n,rate).real();
                phase=std::remainder(phase+kTwoPi*75000/rate*mpx,kTwoPi);
                block[i]=.5f*std::polar(1.f,static_cast<float>(phase));
            }
        }
        receiver.processStereo(block.data(),block.size(),audio);
    }
    ProbeTransform fft(ChannelProbe::fftSize);
    const auto post=probe.take(ProbeTap::ProcessedIf);
    REQUIRE(post.count==fed);
    if (p.mode==DemodMode::Raw) {
        const auto before=fft.measure(probe.take(ProbeTap::FilteredIf),ProbeTap::FilteredIf);
        const auto after=fft.measure(post,ProbeTap::ProcessedIf);
        REQUIRE(at(before,-3000)-at(after,-3000)>55);
        REQUIRE(std::abs(at(before,1500)-at(after,1500))<.1);
        REQUIRE(std::abs(post.energy/post.count-.01)<.001);
        REQUIRE(probe.take(ProbeTap::Mpx).samples.empty()); REQUIRE(probe.take(ProbeTap::Audio).samples.empty());
    } else {
        const auto mpx=probe.take(ProbeTap::Mpx), af=probe.take(ProbeTap::Audio);
        REQUIRE(mpx.rate==rate); REQUIRE(af.rate==48000);
        const auto composite=fft.measure(mpx,ProbeTap::Mpx), output=fft.measure(af,ProbeTap::Audio);
        REQUIRE(at(composite,19000)>-25); REQUIRE(at(composite,57000)>-32);
        REQUIRE(at(output,1500)>-22); REQUIRE(at(output,19000)<-55);
    }
}

TEST_CASE("Two-point probe retains DC and Nyquist amplitude", "[signal-tools][fft]") {
    ProbeTransform analyzer(2);
    ProbeReading reading;
    reading.rate = 48000;
    reading.samples = {cf32{0.5f, 0.0f}, cf32{0.5f, 0.0f}};
    auto spectrum = analyzer.measure(reading, ProbeTap::Audio);
    REQUIRE(spectrum.db.size() == 2);
    CHECK(spectrum.db[0] == Catch::Approx(-6.0206).margin(0.001));
    CHECK(spectrum.db[1] < -100);
    reading.samples[1] = -reading.samples[0];
    spectrum = analyzer.measure(reading, ProbeTap::Mpx);
    CHECK(spectrum.db[0] < -100);
    CHECK(spectrum.db[1] == Catch::Approx(-6.0206).margin(0.001));
}

TEST_CASE("Hann-integrated channel power, 99 percent occupied bandwidth and audio distortion use linear energy", "[signal-tools]") {
    constexpr unsigned n=2048; constexpr double fs=48000; ProbeTransform analyzer(n);
    ProbeReading input; input.rate=fs; input.samples.resize(n); input.format.bandwidth=fs/2;
    for(unsigned i=0;i<n;++i) input.samples[i]=.5f*std::polar(1.f,float(kTwoPi*48*i/n));
    auto iq=analyzer.measure(input,ProbeTap::InputIf);
    REQUIRE(iq.channelDb); CHECK(*iq.channelDb==Catch::Approx(-6.0206).margin(.04));
    REQUIRE(iq.occupiedHz); CHECK(*iq.occupiedHz>2*fs/n); CHECK(*iq.occupiedHz<3.1*fs/n);
    for(unsigned i=0;i<n;++i) input.samples[i]={float(.5*std::cos(kTwoPi*48*i/n)+.05*std::cos(kTwoPi*96*i/n)),0};
    auto audio=analyzer.measure(input,ProbeTap::Audio); REQUIRE(audio.tone);
    CHECK(audio.tone->thd==Catch::Approx(-20).margin(.05)); CHECK(audio.tone->sfdr==Catch::Approx(20).margin(.1));
    CHECK(audio.tone->thdn==Catch::Approx(-20).margin(.05)); CHECK(audio.tone->sinad==Catch::Approx(20.043).margin(.05));
    std::fill(input.samples.begin(),input.samples.end(),cf32{}); CHECK_FALSE(analyzer.measure(input,ProbeTap::Audio).tone);
}
