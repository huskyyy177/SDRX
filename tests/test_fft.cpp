#include "dsp/DspUtil.h"
#include "dsp/Fft.h"
#include "dsp/GpuFft.h"
#include "dsp/ModulationTiming.h"
#include "dsp/TimeLag.h"
#include "dsp/SpectrumEngine.h"
#include "dsp/SpectrumFrameCoalescer.h"
#include "dsp/StreamKernels.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <random>
#include <vector>

using namespace sdrx;

namespace {

std::vector<cf32> randomSignal(std::size_t size, unsigned seed) {
    std::mt19937 generator(seed);
    std::uniform_real_distribution<float> distribution(-1.0f, 1.0f);
    std::vector<cf32> signal(size);
    for (cf32& value : signal) {
        value = cf32(distribution(generator), distribution(generator));
    }
    return signal;
}

} // namespace

TEST_CASE("FFT matches a direct DFT", "[fft]") {
    constexpr std::size_t size = 256;
    const std::vector<cf32> input = randomSignal(size, 1234);
    std::vector<cf32> output = input;

    Fft fft(size);
    fft.forward(output.data());

    double worst = 0.0;
    for (std::size_t k = 0; k < size; ++k) {
        std::complex<double> reference{};
        for (std::size_t n = 0; n < size; ++n) {
            const double angle = -2.0 * std::numbers::pi * static_cast<double>(k * n) / size;
            reference += std::complex<double>(input[n].real(), input[n].imag())
                         * std::complex<double>(std::cos(angle), std::sin(angle));
        }
        worst = std::max(worst, std::abs(std::complex<double>(output[k].real(), output[k].imag()) - reference));
    }
    REQUIRE(worst < 0.05);
}

TEST_CASE("FFT preserves Parseval energy", "[fft]") {
    constexpr std::size_t size = 1024;
    std::vector<cf32> signal = randomSignal(size, 99);
    double timeEnergy = 0.0;
    for (const cf32& value : signal) {
        timeEnergy += static_cast<double>(value.real()) * value.real()
                      + static_cast<double>(value.imag()) * value.imag();
    }

    Fft fft(size);
    fft.forward(signal.data());

    double frequencyEnergy = 0.0;
    for (const cf32& value : signal) {
        frequencyEnergy += static_cast<double>(value.real()) * value.real()
                           + static_cast<double>(value.imag()) * value.imag();
    }
    REQUIRE(std::abs(frequencyEnergy / timeEnergy - static_cast<double>(size)) < 1.0e-3 * size);
}

TEST_CASE("FFT accepts tiny plans and unaligned interleaved buffers", "[fft]") {
    for (std::size_t n : {2,4,8,16,32,128,4096}) {
        CAPTURE(n);
        std::vector<cf32> storage(n+2);
        auto* io = storage.data();
        if ((reinterpret_cast<std::uintptr_t>(io)&15u)==0) ++io;
        io[1]={1,0};
        Fft fft(n);
        fft.forward(io);
        double error = 0;
        for (std::size_t i=0;i<n;++i) error=std::max(error, std::abs(std::complex<double>(io[i]) - std::polar(1., -kTwoPi*i/n)));
        REQUIRE(error < 2e-6);
    }
}

TEST_CASE("Real FFT preserves DC Nyquist and one-sided complex amplitudes", "[fft]") {
    for (std::size_t n : {32,512,2048}) {
        auto ref = randomSignal(n, 982);
        std::vector<float> x(n), y(n);
        for (std::size_t i=0;i<n;++i) { x[i]=ref[i].real()+.25f+((i%2) ? .35f : -.35f); ref[i]={x[i],0}; }
        Fft fft(n); fft.forward(ref.data());
        RealFft real(n);
        std::vector<cf32> bins(n/2+1);
        real.forward(x.data(), bins.data());
        REQUIRE(bins.front().imag()==0); REQUIRE(bins.back().imag()==0);
        for (std::size_t i=0;i<=n/2;++i) REQUIRE(std::abs(bins[i]-ref[i]) < 3e-4f);
        real.inverse(bins.data(), y.data());
        for (std::size_t i=0;i<n;++i) REQUIRE(std::abs(x[i]-y[i]) < 2e-6f);
    }
    REQUIRE_THROWS(RealFft(17));
}

TEST_CASE("Vector spectrum uses the scalar floor, attack, decay and tail", "[fft][simd]") {
    constexpr std::size_t n=71;
    auto x = randomSignal(n, 42);
    for (std::size_t i=0;i<n;++i) x[i] *= std::pow(10.f, float(-int(i%27)));
    x[0]={}; x[1]={2e21f,1e21f};
    for (bool smooth : {false,true}) for (bool raw : {false,true}) {
        std::vector<float> a(n,1e-22f), b(a), d(n), ref(n), r(n), rr(n);
        detail::scalarStreams().spectrumDb(x.data(),a.data(),ref.data(),raw?rr.data():nullptr,n,1e-9,.31f,.91f,smooth);
        detail::streamKernels().spectrumDb(x.data(),b.data(),d.data(),raw?r.data():nullptr,n,1e-9,.31f,.91f,smooth);
        for (std::size_t i=0;i<n;++i) { REQUIRE(std::abs(d[i]-ref[i])<.0001f); REQUIRE(std::abs(r[i]-rr[i])<.0001f); }
    }
}

TEST_CASE("Published spectra outlive their producer and never alias a recycled slot", "[fft][coalescer]") {
    std::shared_ptr<const SpectrumFrame> held;
    {
        SpectrumEngine engine(96000, {1024,WindowType::Rectangular,.5f,-1,0,true});
        SpectrumFrameCoalescer queue;
        auto iq=randomSignal(1024,9);
        auto feed = [&]{ engine.processOwned(iq.data(), iq.size(), [&](SpectrumFrameLease f){queue.push(std::move(f));}); };
        feed(); held=queue.take(); auto previous=held->db;
        feed(); feed(); auto next=queue.take();
        REQUIRE(next->sequence==3); REQUIRE_FALSE(next->maxDb.empty());
        auto data=next->db.data(); next.reset();
        feed(); next=queue.take(); REQUIRE(next->maxDb.empty());
        // Two idle slots; a released one can circulate, but the UI-held one cannot.
        REQUIRE(next->db.data()!=held->db.data()); REQUIRE(held->db==previous);
        REQUIRE(data!=held->db.data());
    }
    REQUIRE(held->sequence==1); REQUIRE(held->db.size()==1024);
}

TEST_CASE("FFT places a pure tone in the expected bin", "[fft]") {
    constexpr std::size_t size = 4096;
    constexpr std::size_t bin = 137;
    constexpr float amplitude = 0.75f;
    std::vector<cf32> signal(size);
    for (std::size_t n = 0; n < size; ++n) {
        const double angle = 2.0 * std::numbers::pi * static_cast<double>(bin * n) / size;
        signal[n] = cf32(amplitude * static_cast<float>(std::cos(angle)),
                         amplitude * static_cast<float>(std::sin(angle)));
    }

    Fft fft(size);
    fft.forward(signal.data());

    const float expected = amplitude * static_cast<float>(size);
    REQUIRE(std::abs(std::abs(signal[bin]) - expected) < 1.0f);
    REQUIRE(std::abs(signal[bin + 1]) < 5.0f);
    REQUIRE(std::abs(signal[bin - 1]) < 5.0f);
}

TEST_CASE("Window functions have the expected coherent gain", "[dsp]") {
    constexpr std::size_t size = 4096;
    const std::vector<float> blackman = makeWindow(size, WindowType::BlackmanHarris);
    double sum = 0.0;
    for (float value : blackman) {
        sum += value;
    }
    REQUIRE(std::abs(sum / size - 0.35875) < 1.0e-4);
    REQUIRE(blackman.front() < 0.001f);
    REQUIRE(blackman[size / 2] > 0.9f);
}

TEST_CASE("Low-pass design is symmetric and has unity DC gain", "[dsp]") {
    const std::vector<float> taps = designLowpass(101, 0.05);
    REQUIRE(taps.size() == 101);
    double sum = 0.0;
    for (float tap : taps) {
        sum += tap;
    }
    REQUIRE(std::abs(sum - 1.0) < 1.0e-5);
    for (std::size_t i = 0; i < taps.size(); ++i) {
        REQUIRE(std::abs(taps[i] - taps[taps.size() - 1 - i]) < 1.0e-6);
    }
}

TEST_CASE("Complex IQ spectrum is calibrated independently of golden recordings", "[fft][spectrum]") {
    for (auto window : {WindowType::Rectangular, WindowType::Hann, WindowType::BlackmanHarris}) {
        for (float amplitude : {1.0f, 0.5f, 0.01f}) {
            CAPTURE(amplitude);
            constexpr std::size_t size = 4096;
            SpectrumConfig config;
            config.fftSize = size;
            config.window = window;
            config.smoothing = 0;
            SpectrumEngine engine(240000, config);
            std::vector<cf32> iq(size);
            for (std::size_t i = 0; i < size; ++i) {
                const double angle = kTwoPi * 137.0 * i / size;
                iq[i] = amplitude * cf32(static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)));
            }
            SpectrumFrame result;
            engine.process(iq.data(), iq.size(), [&](SpectrumFrame&& frame) { result = std::move(frame); });
            REQUIRE(result.peakBin == size / 2 + 137);
            REQUIRE(std::abs(result.peakDb - 20.0 * std::log10(amplitude)) < 0.01);
        }
    }
}

namespace {
SpectrumFrameLease coalescerFrame(std::uint64_t sequence, std::vector<float> db,
                                             double rate = 240000.0, std::size_t fftSize = 4096) {
    SpectrumFrameLease frame(new SpectrumFrame);
    frame->sequence = sequence;
    frame->db = std::move(db);
    frame->sampleRate = rate;
    frame->fftSize = fftSize;
    const auto peak = std::max_element(frame->db.begin(), frame->db.end());
    frame->peakDb = *peak;
    frame->peakBin = static_cast<std::size_t>(std::distance(frame->db.begin(), peak));
    return frame;
}
}

TEST_CASE("UI frame coalescing keeps short pulses while retaining the latest trace", "[fft][coalescer]") {
    SpectrumFrameCoalescer coalescer;
    REQUIRE(coalescer.push(coalescerFrame(1, {-100, -15, -100})));
    REQUIRE_FALSE(coalescer.push(coalescerFrame(2, {-100, -100, -100})));
    auto alreadyMerged = coalescerFrame(3, {-90, -95, -90});
    alreadyMerged->maxDb = {-80, -90, -25};
    auto latestData = alreadyMerged->db.data();
    REQUIRE_FALSE(coalescer.push(std::move(alreadyMerged)));
    const auto batch = coalescer.take();
    REQUIRE(batch);
    REQUIRE(batch->sequence == 3);
    REQUIRE(batch->db.data() == latestData);
    REQUIRE(batch->db == std::vector<float>{-90, -95, -90});
    REQUIRE(batch->maxDb == std::vector<float>{-80, -15, -25});
    REQUIRE(batch->peakDb == -90);
    REQUIRE_FALSE(coalescer.take());

    // Draining ends the batch; quiet input starts a new notification and does
    // not carry an old waterfall maximum into every subsequent batch.
    REQUIRE(coalescer.push(coalescerFrame(4, {-100, -100, -100})));
    REQUIRE(coalescer.take()->peakInput() == std::vector<float>{-100, -100, -100});
}

TEST_CASE("UI frame coalescing discards stale maxima on stream discontinuities", "[fft][coalescer]") {
    SpectrumFrameCoalescer coalescer;
    for (int change = 0; change < 3; ++change) {
        coalescer.reset();
        REQUIRE(coalescer.push(coalescerFrame(100, {-10, -20, -30})));
        auto fresh = coalescerFrame(change == 0 ? 1 : 101, {-100, -100, -100},
                                     change == 1 ? 480000.0 : 240000.0,
                                     change == 2 ? 8192 : 4096);
        const auto expected = fresh->db;
        REQUIRE_FALSE(coalescer.push(std::move(fresh)));
        REQUIRE(coalescer.take()->peakInput() == expected);
    }
    REQUIRE(coalescer.push(coalescerFrame(200, {-10, -10, -10})));
    coalescer.reset();
    REQUIRE_FALSE(coalescer.take());
    REQUIRE(coalescer.push(coalescerFrame(1, {-100, -100, -100})));
    REQUIRE(coalescer.take()->peakInput() == std::vector<float>{-100, -100, -100});
}
TEST_CASE("Maximum FFT resolves two carriers three bins apart", "[fft]") {
    constexpr std::size_t size = kMaxFftSize;
    constexpr double rate = 2400000.0;
    constexpr int firstBin = -12345;
    constexpr int secondBin = firstBin + 3;
    SpectrumEngine engine(rate, {size, WindowType::Rectangular, 0.0f});
    std::array<cf32, 4096> input{};
    const auto stepA = std::polar(1.0, kTwoPi * firstBin / size);
    const auto stepB = std::polar(1.0, kTwoPi * secondBin / size);
    std::complex<double> a = 0.5, b = 0.125;
    unsigned frames = 0;
    for (std::size_t start = 0; start < size; start += input.size()) {
        for (auto& sample : input) { sample = static_cast<cf32>(a + b); a *= stepA; b *= stepB; }
        engine.process(input.data(), input.size(), [&](SpectrumFrame&& frame) {
            ++frames;
            REQUIRE(start + input.size() == size);
            REQUIRE(frame.db.size() == size);
            REQUIRE(frame.sampleEnd == size);
            const auto peak = size / 2 + firstBin;
            REQUIRE(frame.peakBin == peak);
            REQUIRE(std::abs(frame.db[peak] - 20.0 * std::log10(0.5)) < 0.01);
            REQUIRE(std::abs(frame.db[size / 2 + secondBin] - 20.0 * std::log10(0.125)) < 0.01);
            REQUIRE(frame.db[peak + 1] < -95.0);
        });
    }
    REQUIRE(frames == 1);
    REQUIRE_THROWS(Fft(size * 2));
}

TEST_CASE("32768-point spectra use the complete latest window on every 4096-sample hop", "[fft][spectrum]") {
    constexpr std::size_t size = 32768;
    constexpr std::size_t hop = 4096;
    constexpr double rate = 240000.0;
    const auto iq = randomSignal(size + 4 * hop, 420);
    const SpectrumConfig config{size, WindowType::BlackmanHarris, 0.0f, -1, 0, false, 87.5};
    SpectrumEngine sliding(rate, config);
    SpectrumEngine reference(rate, config);
    std::vector<SpectrumFrame> frames;
    const auto collect = [&](SpectrumFrame&& frame) { frames.push_back(std::move(frame)); };

    sliding.process(iq.data(), size - 1, collect);
    REQUIRE(frames.empty());
    for (std::size_t start = size - 1; start < iq.size();) {
        const auto take = std::min<std::size_t>(1231, iq.size() - start);
        sliding.process(iq.data() + start, take, collect);
        start += take;
    }
    REQUIRE(frames.size() == 5);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto& actual = frames[i];
        REQUIRE(actual.sampleEnd == size + i * hop);
        REQUIRE(actual.sequence == i + 1);
        REQUIRE(actual.db.size() == size);
        reference.restart();
        reference.process(iq.data() + i * hop, size, [&](SpectrumFrame&& expected) {
            REQUIRE(actual.peakBin == expected.peakBin);
            REQUIRE(actual.db == expected.db);
        });
    }
}

TEST_CASE("FFT speed limits and backlog shedding preserve a warmed full window", "[fft][spectrum]") {
    constexpr std::size_t size = 32768;
    constexpr std::size_t hop = 4096;
    constexpr std::size_t limitedHop = 40000;
    constexpr double rate = 240000.0;
    const auto iq = randomSignal(size + limitedHop + 3 * hop, 801);
    const SpectrumConfig config{size, WindowType::Hann, 0.0f, -1.0f, 6.0, false, 87.5};
    SpectrumEngine engine(rate, config);
    std::vector<std::uint64_t> ends;
    const auto collect = [&](SpectrumFrame&& frame) { ends.push_back(frame.sampleEnd); };
    engine.process(iq.data(), size + limitedHop, collect);
    REQUIRE(ends == std::vector<std::uint64_t>{size, size + limitedHop});

    engine.setMaxFrameRate(0.0);
    // Consume two history hops with the worker's FFT-skip path, then verify
    // the next frame includes those exact samples.
    engine.process(iq.data() + size + limitedHop, 2 * hop, {});
    engine.process(iq.data() + size + limitedHop + 2 * hop, hop, [&](SpectrumFrame&& actual) {
        ends.push_back(actual.sampleEnd);
        REQUIRE(actual.sequence == 3);
        SpectrumEngine reference(rate, config);
        reference.process(iq.data() + limitedHop + 3 * hop, size, [&](SpectrumFrame&& expected) {
            REQUIRE(actual.db == expected.db);
        });
    });
    REQUIRE(ends == std::vector<std::uint64_t>{size, size + limitedHop, iq.size()});
}

TEST_CASE("An IQ gap discards the overlapping samples and spectral average", "[fft][spectrum]") {
    constexpr std::size_t size = 32768;
    constexpr std::size_t partial = 789;
    constexpr std::uint64_t gap = 90421;
    SpectrumEngine engine(240000.0, {size, WindowType::Rectangular, 0.9f, -1, 0, false, 87.5});
    const std::vector<cf32> strong(size + partial, cf32{1.0f, 0.0f});
    const std::vector<cf32> quiet(size, cf32{0.01f, 0.0f});
    std::vector<SpectrumFrame> frames;
    const auto collect = [&](SpectrumFrame&& frame) { frames.push_back(std::move(frame)); };
    engine.process(strong.data(), strong.size(), collect);
    engine.discardPartial(gap);
    engine.process(quiet.data(), size - 1, collect);
    REQUIRE(frames.size() == 1);
    engine.process(quiet.data() + size - 1, 1, collect);
    REQUIRE(frames.size() == 2);
    REQUIRE(frames[1].sampleEnd == strong.size() + gap + quiet.size());
    REQUIRE(frames[1].peakBin == size / 2);
    REQUIRE(std::abs(frames[1].peakDb + 40.0f) < 0.01f);

    engine.restart();
    frames.clear();
    engine.process(quiet.data(), quiet.size(), collect);
    REQUIRE(frames.size() == 1);
    REQUIRE(frames[0].sampleEnd == size);
    REQUIRE(frames[0].sequence == 1);
}

TEST_CASE("Main FFT defaults to disjoint windows and changes overlap without refilling", "[fft][spectrum]") {
    constexpr std::size_t size = 8192;
    const auto iq = randomSignal(size * 4, 52);
    SpectrumEngine engine(96000, {size, WindowType::Hann, 0.0f});
    std::vector<std::uint64_t> ends;
    const auto collect = [&](SpectrumFrame&& frame) { ends.push_back(frame.sampleEnd); };
    engine.process(iq.data(), 2 * size, collect);
    REQUIRE(ends == std::vector<std::uint64_t>{size, 2 * size});
    engine.setCadence(0, 50);
    engine.process(iq.data() + 2 * size, size / 2, collect);
    REQUIRE(ends.back() == 5 * size / 2);
    engine.setCadence(0, 95);
    engine.process(iq.data(), 409, collect);
    REQUIRE(ends.size() == 3);
    engine.process(iq.data(), 1, collect);
    REQUIRE(ends.back() == 5 * size / 2 + 410);
    engine.setCadence(0, 0);
    engine.process(iq.data(), size - 1, collect);
    REQUIRE(ends.size() == 4);
    engine.process(iq.data(), 1, collect);
    REQUIRE(ends.back() == 7 * size / 2 + 410);
}

TEST_CASE("Cyclic prefix and envelope timing reject periodic carriers and measure repeated bursts", "[analysis]") {
    auto data=randomSignal(64*25,987); std::vector<cf32> ofdm;
    for (int i=0;i<25;++i) {
        auto start=data.begin()+64*i;
        ofdm.insert(ofdm.end(),start+48,start+64); ofdm.insert(ofdm.end(),start,start+64);
    }
    const auto found=measureCyclicPrefix(std::span(ofdm).subspan(11));
    REQUIRE(found); REQUIRE(found->useful==64); REQUIRE(found->prefix==16);
    REQUIRE_FALSE(measureCyclicPrefix(data));
    std::vector<cf32> signal(2048,cf32{.8f,.1f});
    REQUIRE_FALSE(measureCyclicPrefix(signal));
    for (int i=0;i<int(signal.size());++i) if (i%200>=64) signal[i]={};
    auto burst=measureBurstPeriod(signal,48000); REQUIRE(burst); REQUIRE(std::abs(*burst-200./48000)<.00001);
}

TEST_CASE("Optional GPU forward transform agrees with the CPU on a carrier and wideband input", "[fft][gpu]") {
    constexpr unsigned n=262144;
    auto gpu=GpuFft::create(n); if (!gpu) SKIP("cuFFT runtime unavailable");
    auto data=randomSignal(n,21);
    for (unsigned i=0;i<n;++i) data[i]=data[i]*.1f+std::polar(.7f,float(kTwoPi*(i*std::uint64_t(739)%n)/n));
    std::vector<cf32> output(n); REQUIRE(gpu->forward(data.data(),output.data()));
    Fft cpu(n); cpu.forward(data.data());
    double err=0,energy=0;
    for (unsigned i=0;i<n;++i) { err+=std::norm(output[i]-data[i]); energy+=std::norm(data[i]); }
    REQUIRE(std::sqrt(err/energy)<1e-5);
    auto peak=std::max_element(output.begin(),output.end(),[](cf32 a,cf32 b){return std::norm(a)<std::norm(b);});
    REQUIRE(peak-output.begin()==739);
}

TEST_CASE("IQ delay correlation reports signed delays and rejects ambiguous tones", "[tdoa]") {
    auto a=randomSignal(4096,998),b=a;
    std::rotate(b.rbegin(),b.rbegin()+5,b.rend());
    for (auto& value:b) value*=cf32{0,.7f};
    auto plus=correlateIq(a,b,12), minus=correlateIq(b,a,12);
    REQUIRE(plus); REQUIRE(minus); REQUIRE(std::abs(plus->samples-5)<.01); REQUIRE(std::abs(minus->samples+5)<.01);
    REQUIRE_FALSE(correlateIq(a,randomSignal(4096,1234),12));
    for (size_t i=0;i<a.size();++i) a[i]=std::polar(1.f,float(i*.012));
    REQUIRE_FALSE(correlateIq(a,a,12));
}

TEST_CASE("Oversampled phase transitions recover a fractional chip clock", "[timing]") {
    constexpr double samplesPerChip = 8.375, rate = 96000;
    auto noise = randomSignal(4096, 23);
    auto chips = randomSignal(600, 81);
    std::vector<cf32> iq(noise.size());
    for (size_t i = 0; i < iq.size(); ++i) {
        const float chip = chips[size_t((i+2)/samplesPerChip)].real() < 0 ? -1.f : 1.f;
        iq[i] = chip * std::polar(1.f, float(.04*i)) + noise[i]*.025f;
    }
    const auto clock = measurePhaseClock(iq,rate);
    REQUIRE(clock); REQUIRE(std::abs(*clock*samplesPerChip/rate-1)<.001);
    REQUIRE_FALSE(measurePhaseClock(noise,rate));
    std::fill(iq.begin(),iq.end(),cf32{1,0}); REQUIRE_FALSE(measurePhaseClock(iq,rate));
}
