#include "dsp/DspUtil.h"
#include "dsp/Fft.h"
#include "dsp/GpuFft.h"
#include "dsp/ModulationTiming.h"
#include "dsp/TimeLag.h"
#include "ui/WaterfallTimeline.h"
#include "dsp/SpectrumEngine.h"
#include "dsp/SpectrumDensity.h"
#include "dsp/SpectrumFrameCoalescer.h"
#include "dsp/StreamKernels.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <future>
#include <limits>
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

TEST_CASE("FFT plans reject unsupported lengths before allocating workspace", "[fft]") {
    for (int n : {0, 1, 3, 31, 33, 1023, kMaxFftSize + 1, kMaxFftSize * 2}) {
        CAPTURE(n);
        REQUIRE_THROWS_AS(Fft{std::size_t(n)}, std::invalid_argument);
        REQUIRE_THROWS_AS(RealFft{std::size_t(n)}, std::invalid_argument);
    }
    REQUIRE_THROWS_AS(RealFft{16}, std::invalid_argument);
}

TEST_CASE("Real FFT reuses unaligned buffers without changing its inputs or guards", "[fft]") {
    constexpr std::size_t n = 512;
    RealFft fft(n);
    alignas(64) std::array<float, n + 2> input{}, output{};
    alignas(64) std::array<cf32, n / 2 + 3> bins{};
    const cf32 guard{-7.f, 11.f};
    for (float dc : {0.f, 0.25f, -0.75f}) {
        input.fill(7.f);
        output.fill(-42.f);
        bins.fill(guard);
        for (std::size_t i = 0; i < n; ++i)
            input[i + 1] = dc + (i % 2 ? -.125f : .125f) + .5f * float(std::sin(kTwoPi * 7 * i / n));
        const auto original = input;
        fft.forward(input.data() + 1, bins.data() + 1);
        REQUIRE(input == original);
        REQUIRE(bins.front() == guard);
        REQUIRE(bins.back() == guard);
        REQUIRE(std::abs(bins[1] - cf32(dc * n)) < 1e-4f);
        REQUIRE(std::abs(bins[8] - cf32(0, -.25f * n)) < 1e-4f);
        REQUIRE(std::abs(bins[n / 2 + 1] - cf32(.125f * n)) < 1e-4f);
        const auto saved = bins;
        fft.inverse(bins.data() + 1, output.data() + 1);
        REQUIRE(bins == saved);
        REQUIRE(output.front() == -42.f);
        REQUIRE(output.back() == -42.f);
        for (std::size_t i = 1; i <= n; ++i) REQUIRE(std::abs(output[i] - input[i]) < 2e-6f);
    }
}

TEST_CASE("Independent FFT plans can be created, executed and destroyed concurrently", "[fft]") {
    std::vector<std::future<bool>> receivers;
    for (unsigned id = 0; id < 6; ++id) {
        receivers.emplace_back(std::async(std::launch::async, [id] {
            for (unsigned pass = 0; pass < 12; ++pass) {
                const std::size_t n = (pass + id) % 3 == 0 ? 65536 : 4096;
                Fft fft(n);
                RealFft audio(512);
                std::vector<cf32> data(n + 1);
                std::array<float, 512> x{}, y{};
                std::array<cf32, 257> bins{};
                for (unsigned offset = 0; offset <= 1; ++offset) {
                    std::fill(data.begin(), data.end(), cf32{});
                    const cf32 amplitude{float(id + 1), float(pass)};
                    data[offset + n / 4] = amplitude;
                    fft.forward(data.data() + offset);
                    if (std::abs(data[offset + 1] - amplitude * cf32(0, -1)) > 1e-5f) return false;
                    x[id + pass] = float(offset + 1);
                    audio.forward(x.data(), bins.data());
                    audio.inverse(bins.data(), y.data());
                    for (std::size_t i = 0; i < x.size(); ++i)
                        if (!(std::abs(y[i] - x[i]) < 2e-6f)) return false;
                }
            }
            return true;
        }));
    }
    for (auto& receiver : receivers) REQUIRE(receiver.get());
}

TEST_CASE("Vector spectrum uses the scalar floor, attack, decay and tail", "[fft][simd]") {
    constexpr std::size_t n=71;
    auto x = randomSignal(n, 42);
    for (std::size_t i=0;i<n;++i) x[i] *= std::pow(10.f, float(-int(i%27)));
    x[0]={}; x[1]={2e21f,1e21f};
    for (bool smooth : {false,true}) for (bool raw : {false,true}) {
        std::vector<float> a(n,1e-22f), b(a), d(n), ref(n), r(n), rr(n);
        const auto expected = detail::scalarStreams().spectrumDb(x.data(),a.data(),ref.data(),raw?rr.data():nullptr,n,1e-9,.31f,.91f,smooth);
        const auto peak = detail::streamKernels().spectrumDb(x.data(),b.data(),d.data(),raw?r.data():nullptr,n,1e-9,.31f,.91f,smooth);
        REQUIRE(peak.bin == expected.bin);
        REQUIRE(std::abs(peak.db - expected.db) < .0001f);
        for (std::size_t i=0;i<n;++i) { REQUIRE(std::abs(d[i]-ref[i])<.0001f); REQUIRE(std::abs(r[i]-rr[i])<.0001f); }
    }
}

TEST_CASE("Spectrum conversion matches the scalar logarithm and keeps the first tied peak", "[fft][simd]") {
    constexpr std::size_t n = 32771;
    std::vector<cf32> x(n);
    std::vector<float> history(n), actual(n), raw(n);
    for (std::size_t i = 0; i < n; ++i) {
        const float amplitude = float(std::pow(10., -22. + 59. * i / n));
        x[i] = {amplitude, -amplitude / 4};
    }
    auto peak = detail::streamKernels().spectrumDb(x.data(), history.data(), actual.data(), raw.data(), n, 1., 0, 0, false);
    REQUIRE(peak.bin == n - 1);
    REQUIRE(peak.db == actual.back());
    double worst = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double expected = powerToDb(std::norm(std::complex<double>(x[i])));
        if (!std::isfinite(actual[i]) || actual[i] != raw[i]) FAIL("Invalid spectrum at bin " << i);
        worst = std::max(worst, std::abs(expected - actual[i]));
    }
    REQUIRE(worst < 5e-5);
    std::fill(x.begin(), x.end(), cf32{});
    x[3] = x[4] = x.back() = {1.f, 0.f};
    peak = detail::streamKernels().spectrumDb(x.data(), history.data(), actual.data(), nullptr, n, 1., 0, 0, false);
    REQUIRE(peak.bin == 3);
    REQUIRE(peak.db == 0.f);
    REQUIRE(actual[0] == -300.f);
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

TEST_CASE("Waterfall timing follows true FFT centers through 4M padding, merges, rate changes and gaps","[fft][waterfall]") {
    constexpr std::uint64_t size=1u<<22, rate=1024000;
    WaterfallCadence cadence;
    WaterfallHistory history;
    SpectrumFrame frame;
    frame.fftSize=size; frame.sampleRate=rate; frame.rfRevision=1; frame.timeEpoch=1;
    frame.sampleEnd=size;
    auto append=[&](double fps) {
        auto w=cadence.add(frame,double(frame.sampleEnd)/rate,fps);
        history.append(w); return w.count;
    };
    REQUIRE(append(30)==1);
    frame.sampleStart+=size; frame.sampleEnd+=size;
    const int count=append(30);
    REQUIRE(count==122);
    CHECK(history.at(0).window.start==size);
    CHECK_FALSE(history.at(0).repeated);
    CHECK(history.at(80./1024).repeated);
    CHECK(history.delta(0,80./1024)==0.);
    CHECK(std::abs(history.delta(0,count/1024.)-4.096)<1.e-10);
    CHECK_FALSE(history.at(1).valid());
    cadence.reset();
    frame.sampleStart+=size; frame.sampleEnd+=size;
    REQUIRE(append(0)==1);
    CHECK(std::abs(history.delta(0,(count+1)/1024.)-8.192)<1.e-10);
    ++frame.timeEpoch; ++frame.rfRevision; frame.timingUnknown=true; frame.gapBefore=true;
    frame.sampleStart+=size; frame.sampleEnd+=size;
    REQUIRE(append(0)==1);
    CHECK(history.at(0).unknown);
    CHECK(history.at(0).gap);
    CHECK(std::isnan(history.delta(0,1./1024)));
    CHECK(std::isnan(history.delta(-1,0)));
    CHECK(std::isnan(history.delta(NAN,0)));

    // Two pulses are separated by 250 ms. Each is followed by quiet input
    // that the GUI coalesces. Timing must stay on the pulse, not the last FFT.
    history.clear(); cadence.reset();
    SpectrumFrameCoalescer coalescer;
    auto pulse=[&](std::uint64_t i,float power) {
        auto f=coalescerFrame(i,{-100,power,-100},rate,1024);
        f->sampleStart=i*1024; f->sampleEnd=f->sampleStart+1024;
        return f;
    };
    REQUIRE(coalescer.push(pulse(1,-10)));
    REQUIRE_FALSE(coalescer.push(pulse(14,-90)));
    auto a=coalescer.take();
    REQUIRE(a->sampleStart==14*1024);
    history.append(cadence.add(*a,.015,10));
    REQUIRE(coalescer.push(pulse(251,-12)));
    REQUIRE_FALSE(coalescer.push(pulse(296,-94)));
    auto b=coalescer.take();
    history.append(cadence.add(*b,.297,10));
    CHECK(history.at(0).window.start==251*1024);
    CHECK(history.at(0).merged==1);
    CHECK(history.delta(0,2./1024)==.25);
    CHECK(cadence.add(*pulse(301,-1),.302,10).count==0);
    auto group=cadence.add(*pulse(322,-100),.323,10);
    REQUIRE(group.count==1);
    CHECK(group.row.window.start==301*1024);
    CHECK(group.row.merged==1);
    history.append({group.row,1024});
    CHECK(history.at(1).repeated);
    CHECK(history.delta(0,1)==0.);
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

TEST_CASE("First coalesced peak array reuses the retired instantaneous trace", "[fft][coalescer]") {
    for (bool raw : {false, true}) {
        SpectrumFrameCoalescer queue;
        auto retired = coalescerFrame(1, {-80, -40, -85});
        auto latest = coalescerFrame(2, {-70, -75, -90});
        if (raw) {
            retired->rawDb = {-95, -15, -90};
            latest->rawDb = {-85, -70, -5};
        }
        const auto storage = retired->instantaneousDb().data();
        const auto current = latest->instantaneousDb().data();
        REQUIRE(queue.push(std::move(retired)));
        REQUIRE_FALSE(queue.push(std::move(latest)));
        const auto result = queue.take();
        REQUIRE(result->maxDb.data() == storage);
        REQUIRE(result->instantaneousDb().data() == current);
        REQUIRE(result->db == std::vector<float>{-70, -75, -90});
        if (raw) REQUIRE(result->maxDb == std::vector<float>{-85, -15, -5});
        else REQUIRE(result->maxDb == std::vector<float>{-70, -40, -85});
    }
}

TEST_CASE("Peak hold ignores nonfinite levels and recovers across vector tails", "[fft][coalescer][simd]") {
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto inf = std::numeric_limits<float>::infinity();
    const std::array<float, 11> old{-1, nan, inf, -inf, -10, -3, -3, -4, -4, nan, -2};
    const std::array<float, 11> next{-3, -2, -8, -3, -7, inf, nan, -inf, -2, -8, inf};
    const std::array<float, 11> expected{-1, -2, -8, -3, -7, -3, -3, -4, -2, -8, -2};
    for (const auto* kernels : {&detail::scalarStreams(), &detail::streamKernels()}) {
        auto held = old;
        kernels->mergePeaks(held.data(), next.data(), held.size());
        REQUIRE(held == expected);
    }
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

TEST_CASE("A batch retains the peak reset boundary until a renderer consumes it", "[fft][coalescer]") {
    SpectrumFrameCoalescer queue;
    REQUIRE(queue.push(coalescerFrame(1, {-10, -15})));
    auto next = coalescerFrame(2, {-80, -85});
    next->resetPeaks = true;
    REQUIRE_FALSE(queue.push(std::move(next)));
    REQUIRE_FALSE(queue.push(coalescerFrame(3, {-100, -90})));
    const auto batch = queue.take();
    REQUIRE(batch->resetPeaks);
    REQUIRE(batch->peakInput() == std::vector<float>{-80, -85});
    REQUIRE(queue.push(coalescerFrame(4, {-100, -90})));
    REQUIRE_FALSE(queue.take()->resetPeaks);
}
TEST_CASE("Maximum FFT resolves two carriers three bins apart", "[fft]") {
    constexpr std::size_t size = kMaxFftSize;
    constexpr double rate = 2400000.0;
    constexpr int firstBin = -12345;
    constexpr int secondBin = firstBin + 3;
    SpectrumConfig config{size, WindowType::Rectangular, 0.0f};
    SECTION("FFTW on CPU") { config.gpuFft = false; }
    SECTION("Automatic backend") { config.gpuFft = true; }
    SpectrumEngine engine(rate, config);
    if (!config.gpuFft) REQUIRE_FALSE(engine.usingGpu());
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

TEST_CASE("Changing window or smoothing keeps acquired IQ and starts a fresh window average", "[fft][spectrum]") {
    constexpr std::size_t size = 32768;
    SpectrumConfig config{size, WindowType::Rectangular, .85f};
    SpectrumEngine engine(1024000, config);
    SpectrumFrameCoalescer queue;
    const auto sink = [&](SpectrumFrameLease frame) { queue.push(std::move(frame)); };
    std::vector<cf32> strong(size, {1.f, 0.f}), weak(size, {.01f, 0.f});
    engine.processOwned(strong.data(), size, sink);
    engine.processOwned(weak.data(), size - 2, sink);
    config.smoothing = .9f;
    config.decay = .95f;
    config.separateWaterfall = true;
    engine.updateDisplay(config);
    engine.processOwned(weak.data(), 1, sink);
    config.window = WindowType::Hann;
    engine.updateDisplay(config);
    engine.processOwned(weak.data(), 1, sink);
    const auto frame = queue.take();
    REQUIRE(frame->sequence == 2);
    REQUIRE(frame->sampleEnd == 2 * size);
    REQUIRE(std::abs(frame->peakDb + 40.f) < .001f);
    REQUIRE(frame->maxDb.empty());
    REQUIRE(engine.config() == config);
    engine.processOwned(strong.data(), size, sink);
    engine.discardPartial(2048);
    engine.processOwned(weak.data(), size, sink);
    const auto afterGap = queue.take();
    REQUIRE(afterGap->sequence == 4);
    REQUIRE(afterGap->maxDb.empty());
    REQUIRE(std::abs(afterGap->peakDb + 40.f) < .001f);
    config.fftSize *= 2;
    REQUIRE_THROWS_AS(engine.updateDisplay(config), std::invalid_argument);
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

TEST_CASE("Prepared FFTW windows share a process budget and release it on close","[fft][budget]") {
    const auto initial=Fft::resources();
    constexpr std::size_t n=131072;
    for (const unsigned count:{1u,2u,4u}) {
        std::vector<std::unique_ptr<Fft>> clients;
        for(unsigned i=0;i<count;++i) clients.push_back(std::make_unique<Fft>(n));
        REQUIRE(Fft::resources().clients==initial.clients+count);
        std::vector<std::future<bool>> runs;
        for (auto& client:clients) runs.push_back(std::async(std::launch::async,[f=client.get(),limit=initial.budget,count]{
            for(int k=0;k<12;++k) {
                std::fill_n(f->input(),n,cf32{.5f,0});
                const auto* data=f->executePrepared();
                if(data[0]!=cf32(n*.5f,0) || std::abs(data[7])>1e-4f ||
                   f->lastWorkers()>std::max(1u,limit/count)) return false;
            }
            return true;
        }));
        for(auto& future:runs) REQUIRE(future.get());
        CHECK(Fft::resources().peak<=initial.budget);
        CHECK(Fft::resources().active==0);
    }
    CHECK(Fft::resources().clients==initial.clients);
}

TEST_CASE("Spectrum density uses unmerged intervals for duty, mask and gap coverage","[density]") {
    constexpr int n=1024;
    SpectrumEngine fft(102400,{n,WindowType::Rectangular,.9f,-1,0,true,0,false});
    SpectrumDensity d({0,20000,-15,-30,2});
    std::vector<cf32> iq(n);
    SpectrumFrame last;
    for (int i=0;i<20;++i) {
        std::fill(iq.begin(),iq.end(),cf32(i%4==0 ? .5f : .01f,0));
        fft.process(iq.data(),n,[&](SpectrumFrame&& f){d.observe(f);last=std::move(f);});
    }
    d.observe(last);
    auto s=d.snapshot();
    REQUIRE(s.windows==20);
    REQUIRE(s.busy==5*n);
    REQUIRE(s.aboveMask==5*n);
    REQUIRE(s.quantile(.5)==-40);
    REQUIRE(s.quantile(.95)==-6);
    REQUIRE(s.coverage()==1);
    REQUIRE(s.enbw==100);
    last.sampleStart+=n/2;last.sampleEnd+=n/2;
    d.observe(last);
    REQUIRE(d.snapshot().observed==20*n+n/2);
    last.sampleStart+=2*n; last.sampleEnd+=2*n; last.mergedFrames=3;
    d.observe(last);
    REQUIRE(d.snapshot().windows==21);
    last.mergedFrames=0;last.gapBefore=true;
    d.observe(last);
    REQUIRE(std::abs(d.snapshot().coverage()-21.5/22.5)<1e-8);
    last.timeEpoch++;
    d.observe(last);
    REQUIRE(d.snapshot().observed==n);
}
TEST_CASE("Noise density integrates across FFT sizes and windows and resolves adjacent power","[density]") {
    constexpr double rate=102400;
    for (auto window:{WindowType::Rectangular,WindowType::Hann,WindowType::BlackmanHarris})
    for (std::size_t n:{1024,4096}) {
        SpectrumEngine fft(rate,{n,window,0,0,0,true,0,false});
        SpectrumDensity d({0,rate,-20,-30,2});
        std::mt19937 rng(145);
        std::normal_distribution<float> noise(0,.1f);
        std::vector<cf32> iq(n);
        for (int i=0;i<48;++i) {
            for (auto& x:iq) x={noise(rng),noise(rng)};
            fft.process(iq.data(),n,[&](SpectrumFrame&& f){d.observe(f);});
        }
        auto s=d.snapshot();
        REQUIRE(s.windows==48);
        REQUIRE(std::abs(s.quantile(.50)-10*std::log10(.02))<.6);
        REQUIRE(std::abs(s.powerDb-10*std::log10(rate)-10*std::log10(.02/rate))<1.4);
        REQUIRE(s.enbw>=rate/n);
        REQUIRE_FALSE(s.upperValid);
        SpectrumDensity adjacent({0,12800,-40,-40,1});
        for (std::size_t j=0;j<n;++j) iq[j]=cf32(.5f,0)+std::polar(.1f,float(j*2*std::numbers::pi/8));
        fft.process(iq.data(),n,[&](SpectrumFrame&& f){adjacent.observe(f);});
        s=adjacent.snapshot();
        REQUIRE(s.upperValid);
        REQUIRE(std::abs(s.upperDb+20)<.05);
        REQUIRE(s.lowerDb < -75);
        REQUIRE(std::abs(s.powerDb+6.02)<.05);
    }
}
