#include <catch2/catch_test_macros.hpp>
#include "dsp/StreamKernels.h"
#include "dsp/Fft.h"
#include "config/AppConfig.h"
#include "dsp/PowerWindow.h"
#include <array>
#include <cmath>
#include <random>
#include <filesystem>

using namespace sdrx;
TEST_CASE("Stream kernels match the reference across unaligned blocks and feedback boundaries", "[dsp][simd]") {
    if (!detail::cpuHasAvx2()) SKIP("AVX2 unavailable");
    const auto& ref=detail::scalarStreams();
    const auto& simd=detail::avx2Streams();
    std::array<cf32, 127> input;
    std::mt19937 rng(481);
    std::uniform_real_distribution<float> noise(-1,1);
    for (auto& x : input) x={noise(rng),noise(rng)};
    input[24]={}; input[49]={};
    for (std::size_t n : {0,1,3,7,8,9,16,19,126}) {
        CAPTURE(n);
        const auto* in=input.data()+1;
        auto mixedA=input, mixedB=input;
        detail::Oscillator a=std::polar(1.0,0.73), b=a, step=std::polar(1.0,-0.312);
        ref.mix(in,mixedA.data()+1,n,a,step);
        simd.mix(mixedB.data()+1,mixedB.data()+1,n,b,step);
        REQUIRE(std::abs(a-b)<1e-12);
        for (std::size_t i=1;i<=n;++i) REQUIRE(std::abs(mixedA[i]-mixedB[i])<4e-7f);
        std::array<float,256> x{}, y{}, q{}, r{};
        for (auto mode : {detail::Detector::Envelope,detail::Detector::Real,detail::Detector::Iq,detail::Detector::Power}) {
            ref.detect(in,x.data(),q.data(),n,mode,2.2f); simd.detect(in,y.data(),r.data(),n,mode,2.2f);
            for (std::size_t i=0;i<n;++i) { REQUIRE(std::abs(x[i]-y[i])<8e-7f); REQUIRE(q[i]==r[i]); }
        }
        REQUIRE(std::abs(ref.energy(in,n)-simd.energy(in,n))<2e-5);
        cf32 previousA{}, previousB{};
        ref.fm(in,x.data(),n,previousA,1.3f);
        const auto cut=n/3;
        simd.fm(in,y.data(),cut,previousB,1.3f); simd.fm(in+cut,y.data()+cut,n-cut,previousB,1.3f);
        REQUIRE(previousA==previousB);
        for (std::size_t i=0;i<n;++i) REQUIRE(std::abs(x[i]-y[i])<1.6e-6f);
        for (bool use : {false,true}) {
            auto f=x, g=x;
            detail::AudioState sa{0.12,0.02,-0.03}, sb=sa;
            ref.filter(f.data(),n,sa,0.14,true,use,0.993);
            simd.filter(g.data(),cut,sb,0.14,true,use,0.993); simd.filter(g.data()+cut,n-cut,sb,0.14,true,use,0.993);
            for (std::size_t i=0;i<n;++i) REQUIRE(std::abs(f[i]-g[i])<2e-6f);
            REQUIRE(std::abs(sa.dc-sb.dc)<1e-12);
        }
        for (auto layout : {detail::GateLayout::Mono,detail::GateLayout::Stereo,detail::GateLayout::Fold}) {
            for (unsigned i=0;i<2*n;++i) x[i]=y[i]=noise(rng);
            double sa=0.15,sb=sa;
            ref.gate(x.data(),x.data(),n,layout,sa,1,0.987);
            simd.gate(y.data(),y.data(),n,layout,sb,1,0.987);
            const auto used=n*(layout==detail::GateLayout::Stereo?2:1);
            for (std::size_t i=0;i<used;++i) REQUIRE(std::abs(x[i]-y[i])<2e-7f);
            REQUIRE(std::abs(sa-sb)<1e-13);
        }
        for (std::size_t i=0;i<n;++i) x[i]=y[i]=noise(rng)*3;
        x[0]=y[0]=std::numeric_limits<float>::infinity();
        ref.monitor(x.data(),n,0.1,0.003,17); simd.monitor(y.data(),n,0.1,0.003,17);
        for (std::size_t i=0;i<n;++i) REQUIRE(std::abs(x[i]-y[i])<3e-7f);
    }
}
TEST_CASE("Optional IF and audio kernels match the scalar stream including state and ring edges", "[dsp][simd]") {
    if (!detail::cpuHasAvx2()) SKIP("AVX2 unavailable");
    const auto& ref = detail::scalarStreams();
    const auto& vec = detail::avx2Streams();
    std::array<cf32, 259> iq;
    std::array<float, 518> audio;
    std::mt19937 gen(49);
    std::uniform_real_distribution<float> random(-1, 1);
    for (auto& z : iq) z = {random(gen), random(gen)};
    for (auto& v : audio) v = random(gen);
    for (std::size_t n : {0, 1, 4, 7, 8, 13, 37, 256, 257}) {
        CAPTURE(n);
        std::array<cf32, 259> x{}, y{};
        std::array<float, 259> a{}, b{}, estimate{}, local{};
        const auto* z = iq.data()+1;
        const auto* w = audio.data()+1;
        ref.windowReal(w, w, x.data(), n); vec.windowReal(w, w, y.data(), n);
        REQUIRE(x == y);
        ref.windowIq(z, w, x.data(), n); vec.windowIq(z, w, y.data(), n);
        REQUIRE(x == y);
        ref.overlapIq(z, w, x.data(), n, .125f); vec.overlapIq(z, w, y.data(), n, .125f);
        REQUIRE(x == y);
        ref.overlapReal(z, w, a.data(), n, .5f); vec.overlapReal(z, w, b.data(), n, .5f);
        REQUIRE(a == b);
        for (auto channels : {1u, 2u}) {
            ref.audioPower(w, a.data(), n, channels); vec.audioPower(w, b.data(), n, channels);
            REQUIRE(a == b);
        }
        ref.addPower(z, a.data(), n, .5f); vec.addPower(z, b.data(), n, .5f);
        REQUIRE(a == b);
        ref.estimateNoise(a.data(), estimate.data(), n, 1.191649f);
        vec.estimateNoise(b.data(), local.data(), n, 1.191649f);
        REQUIRE(estimate == local);
        ref.conjugateGain(x.data(), a.data(), n); vec.conjugateGain(y.data(), b.data(), n);
        REQUIRE(x == y);
        ref.spectralGate(x.data(), a.data(), n, .003f); vec.spectralGate(y.data(), b.data(), n, .003f);
        double ma = .04, mb = ma;
        ref.fmReplica(x.data(), n, ma, .002, .9f);
        const auto first = n / 2;
        vec.fmReplica(y.data(), first, mb, .002, .9f);
        vec.fmReplica(y.data()+first, n-first, mb, .002, .9f);
        REQUIRE(std::abs(ma-mb) < 1e-7);
        ref.subtractRotated(z, x.data(), x.data(), n, {.8f, .6f});
        vec.subtractRotated(z, y.data(), y.data(), n, {.8f, .6f});
        for (size_t i = 0; i < n; ++i) {
            REQUIRE(std::abs(x[i]-y[i]) < 2e-6f);
            REQUIRE(std::abs(a[i]-b[i]) < 2e-6f);
        }
    }
}
TEST_CASE("Power calibration interpolates only inside measured frequency and gain brackets", "[config][calibration]") {
    AppConfig config;
    auto& curve=config.display.calibration;
    REQUIRE(curve.record({"dev-A",0,90000000,-40})); REQUIRE(curve.record({"dev-A",0,100000000,-36}));
    REQUIRE(curve.record({"dev-A",1000,90000000,-50})); REQUIRE(curve.record({"dev-A",1000,100000000,-46}));
    REQUIRE(curve.offset("dev-A",500,95000000).value()==-43);
    REQUIRE_FALSE(curve.offset("dev-A",-1,95000000)); REQUIRE_FALSE(curve.offset("dev-A",500,100000001));
    REQUIRE_FALSE(curve.offset("other rate/stages",0,90000000));
    REQUIRE(curve.record({"dev-A",0,90000000,-38})); REQUIRE(curve.references().size()==4);
    REQUIRE_FALSE(curve.record({"dev-A",0,1,std::numeric_limits<double>::quiet_NaN()}));
    const auto file=std::filesystem::temp_directory_path()/("sdrx-power-"+std::to_string(std::random_device{}())+".toml");
    PowerReference point{"dev-A",0,90000000,-38};
    point.referenceSource="source-3";point.environment="22 C";point.referenceChannel=1;
    point.measuredUtc=1000;point.expiresUtc=2000;point.samples=96000;point.meanPower=.125;point.variance=.012;
    point.lossDb=2;point.sampleRate=48000;point.uncertaintyDb=.6;
    REQUIRE(curve.record(point));
    CHECK(curve.offset("dev-A",0,90000000,1500));
    CHECK_FALSE(curve.offset("dev-A",0,90000000,2000));
    CHECK_FALSE(curve.offset("dev-A",500,95000000,2100));
    config.display.device_curve=true;
    REQUIRE(config.save(file,nullptr));
    auto restored=AppConfig::load(file,nullptr);
    std::filesystem::remove(file);
    REQUIRE(restored.display.device_curve);
    REQUIRE(restored.display.calibration.offset("dev-A",0,90000000).value()==-38);
    const auto& saved=restored.display.calibration.references().front();
    CHECK(saved.referenceChannel==1);CHECK(saved.referenceSource=="source-3");
    CHECK(saved.environment=="22 C");CHECK(saved.samples==96000);CHECK(saved.variance==.012);
    CHECK(saved.lossDb==2);CHECK(saved.uncertaintyDb==.6);
    CHECK_FALSE(restored.display.calibration.offset("dev-A",0,90000000,2100));
    restored.display.calibration.forget("dev-A"); REQUIRE(restored.display.calibration.references().empty());
}

TEST_CASE("Power reference uses a contiguous DSP window and rejects gaps, clipping and invalid samples","[dsp][calibration]") {
    PowerWindow probe;
    probe.begin();
    std::vector<cf32> warm(500,{.75f,0.f});
    probe.consume(warm,1000);
    CHECK(probe.result().samples==0);
    std::vector<cf32> iq(2027);
    for (std::size_t i=0;i<iq.size();++i) iq[i]=i%2 ? cf32(.25f,0) : cf32(0,.5f);
    probe.consume(std::span(iq).first(753),1000);
    CHECK(probe.result().samples==753);
    probe.consume(std::span(iq).subspan(753),1000);
    auto sample=probe.result();
    CHECK(sample.complete);CHECK(sample.samples==2000);
    CHECK(std::abs(sample.mean-.15625)<1.e-12);
    CHECK(std::abs(sample.variance-.09375*.09375*2000/1999)<1.e-12);
    probe.begin();probe.consume(warm,1000);probe.interrupt();probe.consume(iq,1000);
    CHECK(probe.result().interrupted);CHECK_FALSE(probe.result().complete);
    probe.begin();probe.consume(warm,1000);probe.consume(iq,1024);
    CHECK(probe.result().interrupted);
    for (auto v:{1.f,-1.f,std::numeric_limits<float>::quiet_NaN()}) {
        probe.begin();warm[3]={v,0};probe.consume(warm,1000);
        CHECK(probe.result().overloaded);CHECK_FALSE(probe.result().complete);
    }
}

TEST_CASE("Synthetic held-out carriers agree with calibration across gain and frequency","[calibration]") {
    PowerCalibration table;
    const auto measure=[](double gain,long long hz,double inputDbm) {
        const double dbfs=inputDbm+30.+gain-.3*(hz/1.e6-100.);
        auto amplitude=float(std::pow(10.,dbfs/20.));
        PowerWindow probe;probe.begin();
        std::array<cf32,307> iq{};
        for (std::size_t n=0;n<30000;n+=iq.size()) {
            for (std::size_t i=0;i<iq.size();++i) iq[i]=std::polar(amplitude,float(2*kPi*1297*((n+i)%12000)/12000.));
            probe.consume(iq,12000);
        }
        auto result=probe.result();REQUIRE(result.complete);
        return 10.*std::log10(result.mean);
    };
    for(int gain:{0,10,20}) for(int hz:{90,100,110}) {
        const auto f=hz*1000000LL;
        REQUIRE(table.record({"fixture",gain*100,f,-65-measure(gain,f,-65)}));
    }
    for (int gain:{3,8,12,17}) for(int mhz:{92,97,103,107}) {
        const auto hz=mhz*1000000LL;
        auto offset=table.offset("fixture",gain*100,hz);REQUIRE(offset);
        CHECK(std::abs(measure(gain,hz,-71.5)+*offset+71.5)<.0001);
    }
}
