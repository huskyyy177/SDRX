#include "core/ReceiverEngine.h"
#include "core/SoapySource.h"
#include "audio/MonitorGain.h"
#include "audio/MonitorBuffer.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace sdrx;
namespace {
struct EngineTemp {
    std::filesystem::path directory = std::filesystem::temp_directory_path()
        / ("sdrx-engine-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    EngineTemp() { std::filesystem::create_directory(directory); }
    ~EngineTemp() { std::error_code error; std::filesystem::remove_all(directory, error); }
    std::filesystem::path path(const char* name) const { return directory / name; }
};
template<class Predicate>
bool waitUntil(Predicate predicate, std::chrono::milliseconds timeout = std::chrono::seconds(3)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    do {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (std::chrono::steady_clock::now() < deadline);
    return predicate();
}
class BrokenSource final : public ISampleSource {
public:
    explicit BrokenSource(bool throws) : throws_(throws) { info_.name = "Deliberately failing test source"; }
    const SourceInfo& info() const override { return info_; }
    std::ptrdiff_t read(cf32*, std::size_t) override {
        if (throws_) throw std::runtime_error("test device disconnected");
        return -1;
    }
    std::string lastError() const override { return "test device disconnected"; }
private:
    bool throws_;
    SourceInfo info_;
};
class FiniteDemoSource final : public ISampleSource {
public:
    const SourceInfo& info() const override { return demo_.info(); }
    bool start(std::string* error = nullptr) override { return demo_.start(error); }
    void requestStop() override { demo_.requestStop(); }
    std::ptrdiff_t read(cf32* dst, std::size_t count) override {
        const auto wanted = std::min(count, remaining_);
        if (wanted == 0) return 0;
        const auto got = demo_.read(dst, wanted);
        if (got > 0) remaining_ -= static_cast<std::size_t>(got);
        return got;
    }
    bool endOfStream() const override { return remaining_ == 0; }
private:
    DemoSource demo_{DemoMode::NfmTone, 240000, false};
    std::size_t remaining_ = 240000; // Fits in the receiver ring even with no consumer progress.
};
// A source that exposes a read boundary without relying on receiver timing.
// Each released block has its own sample value, making old/new blocks distinguishable.
class GatedSource final : public ISampleSource {
public:
    const SourceInfo& info() const override { return info_; }
    bool start(std::string* = nullptr) override {
        std::lock_guard lock(mutex_); stopped_.store(false); return true;
    }
    void requestStop() override {
        { std::lock_guard lock(mutex_); ++stopRequests; stopped_.store(true); }
        ready_.notify_all();
    }
    std::ptrdiff_t read(cf32* dst, std::size_t count) override {
        const auto block = ++readsEntered;
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [&] { return stopped_.load() || permitted_ >= block; });
        if (stopped_.load()) return 0;
        std::fill_n(dst, count, cf32(static_cast<float>(block) / 8.0f, 0.0f));
        position_.store(position_.load() + static_cast<double>(count) / info_.sampleRate);
        return static_cast<std::ptrdiff_t>(count);
    }
    void release(unsigned block) {
        { std::lock_guard lock(mutex_); permitted_ = block; }
        ready_.notify_all();
    }
    bool seek(double seconds) override { ++seekCalls; position_.store(seconds); return true; }
    bool setFrequencyCorrection(double ppm) override {
        if (!std::isfinite(ppm) || std::abs(ppm) > 1000.0) return false;
        ++correctionCalls; correction.store(ppm); return true;
    }
    double positionSeconds() const override { return position_.load(); }
    double durationSeconds() const override { return 5.0; }
    std::atomic<unsigned> readsEntered{0}, stopRequests{0}, seekCalls{0};
    std::atomic<unsigned> correctionCalls{0};
    std::atomic<double> correction{0.0};
private:
    SourceInfo info_;
    std::mutex mutex_;
    std::condition_variable ready_;
    unsigned permitted_ = 0;
    std::atomic<bool> stopped_{false};
    std::atomic<double> position_{0.0};
};
std::uint32_t little32(const unsigned char* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8)
        | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
std::vector<float> readMonoWav(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    input.seekg(12);
    for (;;) {
        unsigned char chunk[8]{};
        input.read(reinterpret_cast<char*>(chunk), 8);
        if (!input) return {};
        const auto size = little32(chunk + 4);
        if (std::memcmp(chunk, "data", 4) == 0) {
            std::vector<float> data(size / sizeof(float));
            input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
            return input ? data : std::vector<float>{};
        }
        input.seekg(size + (size & 1u), std::ios::cur);
    }
}
double tailRms(const std::vector<float>& audio) {
    const auto count = std::min<std::size_t>(audio.size(), 24000);
    double power = 0;
    for (auto i = audio.size() - count; i < audio.size(); ++i) power += double(audio[i]) * audio[i];
    return count == 0 ? 0.0 : std::sqrt(power / count);
}
}

TEST_CASE("Receiver reports source errors and joins its workers safely", "[engine]") {
    bool throws = false;
    SECTION("negative read result") { throws = false; }
    SECTION("driver exception") { throws = true; }
    ReceiverEngine engine(std::make_unique<BrokenSource>(throws), {}, {}, nullptr);
    (void)engine.start(false);
    REQUIRE(waitUntil([&] { return !engine.lastError().empty() && !engine.running(); }));
    REQUIRE(engine.lastError().find("test device disconnected") != std::string::npos);
    engine.stop();
    engine.stop();
}

TEST_CASE("Spectrum worker reports its own busy time independently of the demodulator", "[engine][fft]") {
    ReceiverEngine engine(std::make_unique<DemoSource>(DemoMode::NfmTone, 240000, true), {}, {}, nullptr);
    // Frame delivery is on the spectrum worker. Give it measurable work even for a small FFT.
    engine.setFrameCallback([](auto) { std::this_thread::sleep_for(std::chrono::milliseconds(8)); });
    REQUIRE(engine.start(false));
    REQUIRE(waitUntil([&] {
        const auto stats = engine.stats();
        return stats.fftFps > 0.0 && stats.fftLoadPercent >= 5.0 && stats.fftLoadPercent <= 100.0
            && stats.dspLoadPercent > 0.0 && stats.dspLoadPercent <= 100.0;
    }, std::chrono::seconds(4)));
    engine.stop();
    REQUIRE(engine.stats().fftLoadPercent == 0.0);
    REQUIRE(engine.stats().dspLoadPercent == 0.0);
}

TEST_CASE("Monitor latency trims or primes at the callback boundary without breaking stereo", "[engine][audio]") {
    SpscRingBuffer<float> ring(32768);
    std::vector<float> input(24000);
    for (std::size_t i=0; i<input.size(); ++i) input[i]=float(i+1);
    MonitorBuffer monitor;
    std::array<float,960> out{};
    REQUIRE(ring.write(input.data(), 9600)==9600);
    REQUIRE(monitor.render(ring,out.data(),480,2,48000,80)); REQUIRE(out.front()==1);
    REQUIRE(monitor.render(ring,out.data(),480,2,48000,20)); REQUIRE(out.front()==7681);
    REQUIRE(monitor.render(ring,out.data(),480,2,48000,250)); REQUIRE(out.front()==0);
    REQUIRE(ring.readAvailable()==960);
    REQUIRE(ring.write(input.data(),23040)==23040);
    REQUIRE(monitor.render(ring,out.data(),480,2,48000,250)); REQUIRE(out.front()==8641);
    REQUIRE(monitor.target==24000);
}

TEST_CASE("A stalled mix bus retains at most 100 ms and balanced large blocks are never truncated", "[engine][audio]") {
    MixCarry carry;
    std::vector<float> bus(2*480, .25f);
    std::size_t lost=0;
    for (int i=0;i<12000;++i) {
        bus[bus.size()-2]=float(i); bus.back()=-float(i);
        lost+=carry.mix(bus,{},1,1);
    }
    REQUIRE(carry.size()==2*MixCarry::maxFrames);
    REQUIRE(lost==12000*480-MixCarry::maxFrames);
    std::vector<float> out(carry.size());
    REQUIRE(carry.mix({},out,1,1)==0);
    REQUIRE(out[958]==11990.f); REQUIRE(out.back()==-11999.f);
    std::vector<float> large(8*MixCarry::maxFrames,.25f), mixed(large.size());
    REQUIRE(carry.mix(large,mixed,1,1)==0); REQUIRE(carry.size()==0); REQUIRE(mixed==large);
}

TEST_CASE("An FFT larger than the transport FIFO accumulates continuous IQ while latency changes", "[engine][fft][recording]") {
    constexpr std::size_t n = 1u<<21;
    EngineTemp files;
    ReceiverEngine engine(std::make_unique<DemoSource>(DemoMode::NfmTone,1024000,true),
        {n,WindowType::Rectangular,0.f}, {}, nullptr);
    std::atomic_uint64_t end{0};
    engine.setFrameCallback([&](auto f){ if (!end.load()) end=f->sampleEnd; });
    REQUIRE(engine.start(false));
    REQUIRE(engine.startIqRecording(files.path("latency.wav")));
    engine.setAudioLatency(250);
    REQUIRE(waitUntil([&]{return engine.stats().iqRecordingBytes>65536; }));
    engine.setAudioLatency(20);
    REQUIRE(waitUntil([&]{return end.load()!=0;},std::chrono::seconds(7)));
    REQUIRE(engine.stats().spectrumQueueDropped==0);
    REQUIRE(engine.stats().iqRecording); REQUIRE(end.load()==n);
    engine.stop();
    WavIqSource recording(files.path("latency.wav"),false,false);
    REQUIRE(recording.isOpen()); REQUIRE(recording.durationSeconds()>1.5);
}

TEST_CASE("Overflow of the spectrum FIFO discards the old partial window and reports only display loss", "[engine][fft]") {
    auto source=std::make_unique<GatedSource>(); auto* gate=source.get();
    std::promise<void> release;
    auto proceed=release.get_future();
    std::atomic_uint64_t latest{0}; std::atomic<float> peak{0};
    ReceiverEngine engine(std::move(source), {4096,WindowType::Rectangular,.95f}, {}, nullptr);
    // Always release the worker before ReceiverEngine's destructor joins it, even on an assertion failure.
    struct Unlock { std::promise<void>* p; ~Unlock(){ if(p) p->set_value(); } } unlock{&release};
    engine.setFrameCallback([&](auto frame){
        peak=frame->peakDb; latest=frame->sampleEnd;
        if (frame->sequence==1) proceed.wait();
    });
    REQUIRE(engine.start(false));
    gate->release(1);
    REQUIRE(waitUntil([&]{return latest.load()==4096;}));
    gate->release(258); // 256 unread blocks fill 2^20 samples; the next write drops them.
    REQUIRE(waitUntil([&]{return gate->readsEntered.load()>=259;}));
    REQUIRE(engine.stats().spectrumQueueDropped==(1u<<20));
    release.set_value(); unlock.p=nullptr;
    REQUIRE(waitUntil([&]{return latest.load()==258*4096;}));
    REQUIRE(std::abs(peak.load()-20*std::log10(258./8))<.001);
    engine.stop();
}

TEST_CASE("FFT, channel and RF retuning preserve IQ recording in correctly tagged segments", "[engine][recording]") {
    EngineTemp files;
    ReceiverEngine engine(std::make_unique<DemoSource>(DemoMode::NfmTone, 240000, true), {}, {}, nullptr);
    std::atomic<std::size_t> latestFft{0};
    engine.setFrameCallback([&](std::shared_ptr<const SpectrumFrame> frame) { latestFft.store(frame->fftSize); });
    REQUIRE(engine.setCenterFrequency(145500000.0));
    REQUIRE(engine.startIqRecording(files.path("iq.wav")));
    REQUIRE(engine.start(false));
    REQUIRE(waitUntil([&] { return engine.stats().samplesRead >= 8192; }));
    SpectrumConfig display;
    display.fftSize = 2048;
    display.smoothing = 0.2f;
    engine.setSpectrumConfig(display);
    auto demod = engine.demodParams();
    demod.offsetHz = 30000.0;
    engine.setDemodParams(demod);
    REQUIRE(engine.setCenterFrequency(146000000.0));
    REQUIRE(engine.sourceInfo().centerFrequency == 146000000.0);
    const auto before = engine.stats().samplesRead;
    REQUIRE(waitUntil([&] { return engine.stats().samplesRead >= before + 8192; }));
    REQUIRE(waitUntil([&] { return latestFft.load() == 2048; }));
    REQUIRE(engine.running());
    REQUIRE(engine.stats().iqRecording);
    engine.stop();
    WavIqSource recorded(files.path("iq.wav"), false, false);
    REQUIRE(recorded.isOpen());
    REQUIRE(recorded.info().centerFrequency == 145500000.0);
    WavIqSource next(files.path("iq.part002.wav"), false, false);
    REQUIRE(next.isOpen());
    REQUIRE(next.info().centerFrequency == 146000000.0);
    REQUIRE(next.info().recordedRf->sampleStart > 0);
    REQUIRE(recorded.durationSeconds() > 0.02);
    std::vector<cf32> iq(4096);
    REQUIRE(recorded.read(iq.data(), iq.size()) > 0);
}

TEST_CASE("IQ recording describes the processing applied to the actual sample stream", "[engine][recording]") {
    EngineTemp files;
    for (const bool correct : {false, true}) {
        for (const bool invert : {false, true}) {
            CAPTURE(correct, invert);
            const auto basename = std::to_string(correct) + std::to_string(invert) + ".wav";
            const auto path = files.directory / basename;
            ReceiverEngine engine(std::make_unique<FiniteDemoSource>(), {}, {}, nullptr);
            REQUIRE(engine.setInputCorrection(correct, invert));
            REQUIRE(engine.startIqRecording(path));
            REQUIRE(engine.setInputCorrection(correct, invert));
            REQUIRE_FALSE(engine.setInputCorrection(!correct, invert));
            REQUIRE_FALSE(engine.setInputCorrection(correct, !invert));
            REQUIRE(engine.start(false));
            REQUIRE(waitUntil([&] { return engine.stats().iqRecordingBytes >= 8192 * sizeof(cf32); }));
            engine.stop();

            auto metadataPath = path; metadataPath += ".json";
            std::ifstream metadata(metadataPath, std::ios::binary);
            const std::string json{std::istreambuf_iterator<char>(metadata), std::istreambuf_iterator<char>()};
            REQUIRE(json.find(correct ? "\"iq_correction\": true," : "\"iq_correction\": false,") != std::string::npos);
            REQUIRE(json.find(invert ? "\"invert_spectrum\": true," : "\"invert_spectrum\": false,") != std::string::npos);

            WavIqSource source(path, false, false);
            REQUIRE(source.isOpen());
            REQUIRE(source.info().recordedIqProcessing.has_value());
            REQUIRE(source.info().recordedIqProcessing->correction == correct);
            REQUIRE(source.info().recordedIqProcessing->invertSpectrum == invert);
            std::vector<cf32> actual(8192), expected(actual.size());
            REQUIRE(source.read(actual.data(), actual.size()) == static_cast<std::ptrdiff_t>(actual.size()));
            DemoSource raw(DemoMode::NfmTone, 240000, false);
            REQUIRE(raw.read(expected.data(), expected.size()) == static_cast<std::ptrdiff_t>(expected.size()));
            IqCorrection reference;
            reference.process(expected.data(), expected.size(), 240000, correct, invert);
            REQUIRE(std::equal(actual.begin(), actual.end(), expected.begin(), [](cf32 a, cf32 b) {
                return std::abs(a - b) < 1e-6f;
            }));
        }
    }
}

TEST_CASE("Realtime source controls respond promptly and recording started during reception contains IQ", "[engine][recording]") {
    EngineTemp files;
    ReceiverEngine engine(std::make_unique<DemoSource>(DemoMode::NfmTone, 240000, true), {}, {}, nullptr);
    REQUIRE(engine.start(false));
    REQUIRE(waitUntil([&] { return engine.stats().samplesRead >= 8192; }));

    auto record = std::async(std::launch::async, [&] { return engine.startIqRecording(files.path("live-iq.wav")); });
    const bool recordResponsive = record.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
    if (!recordResponsive) engine.stop();
    REQUIRE(recordResponsive);
    REQUIRE(record.get());

    // Repeated source controls must also get priority over a continuously paced reader.
    // Stop IQ recording before moving its RF center (metadata is fixed at its start).
    REQUIRE(waitUntil([&] { return engine.stats().iqRecordingBytes >= 32768; }));
    const auto bytesBeforeDuplicate = engine.stats().iqRecordingBytes;
    REQUIRE_FALSE(engine.startIqRecording(files.path("duplicate-iq.wav")));
    REQUIRE(engine.stats().iqRecording);
    REQUIRE_FALSE(std::filesystem::exists(files.path("duplicate-iq.wav")));
    REQUIRE(waitUntil([&] { return engine.stats().iqRecordingBytes > bytesBeforeDuplicate; }));
    engine.stopIqRecording();
    for (int i = 0; i < 5; ++i) {
        auto tune = std::async(std::launch::async, [&] { return engine.setCenterFrequency(145500000.0 + i * 1000.0); });
        const bool tuneResponsive = tune.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
        if (!tuneResponsive) engine.stop();
        REQUIRE(tuneResponsive);
        REQUIRE(tune.get());
    }
    engine.stop();
    WavIqSource recorded(files.path("live-iq.wav"), false, false);
    REQUIRE(recorded.isOpen());
    REQUIRE(recorded.durationSeconds() > 0.0);
    std::vector<cf32> iq(4096);
    REQUIRE(recorded.read(iq.data(), iq.size()) > 0);
    REQUIRE(std::any_of(iq.begin(), iq.end(), [](cf32 sample) { return std::norm(sample) > 0.01f; }));
}

TEST_CASE("IQ recording starts after an in-flight source read", "[engine][recording]") {
    EngineTemp files;
    auto source = std::make_unique<GatedSource>();
    auto* gate = source.get();
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    REQUIRE(engine.start(false));
    REQUIRE(waitUntil([&] { return gate->readsEntered.load() == 1; }));
    std::promise<void> requested;
    auto record = std::async(std::launch::async, [&] {
        requested.set_value();
        return engine.startIqRecording(files.path("boundary.wav"));
    });
    requested.get_future().wait();
    const bool waitedForRead = record.wait_for(std::chrono::milliseconds(20)) == std::future_status::timeout;
    gate->release(1);
    const bool responsive = record.wait_for(std::chrono::milliseconds(500)) == std::future_status::ready;
    if (!responsive) engine.stop();
    REQUIRE(waitedForRead);
    REQUIRE(responsive);
    REQUIRE(record.get());
    gate->release(2);
    REQUIRE(waitUntil([&] { return engine.stats().samplesRead == 8192; }));
    engine.stop();
    WavIqSource recorded(files.path("boundary.wav"), false, false);
    REQUIRE(recorded.isOpen());
    std::vector<cf32> samples(8192);
    REQUIRE(recorded.read(samples.data(), samples.size()) == 4096);
    REQUIRE(std::all_of(samples.begin(), samples.begin() + 4096, [](cf32 sample) {
        return sample == cf32(0.25f, 0.0f);
    }));
}

TEST_CASE("Playback seek rejects active recordings without touching the source", "[engine][wav][recording]") {
    EngineTemp files;
    auto source = std::make_unique<GatedSource>();
    auto* gate = source.get();
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    bool iq = false, audio = false;
    SECTION("IQ recording") { iq = true; }
    SECTION("audio recording") { audio = true; }
    SECTION("both recordings") { iq = true; audio = true; }
    if (iq) REQUIRE(engine.startIqRecording(files.path("seek-iq.wav")));
    if (audio) REQUIRE(engine.startAudioRecording(files.path("seek-audio.wav")));
    REQUIRE(engine.start(false));
    REQUIRE(waitUntil([&] { return gate->readsEntered.load() == 1; }));
    const auto stopsBefore = gate->stopRequests.load();
    REQUIRE_FALSE(engine.seek(2.0));
    REQUIRE(engine.running());
    REQUIRE(engine.stats().iqRecording == iq);
    REQUIRE(engine.stats().audioRecording == audio);
    REQUIRE(engine.positionSeconds() == 0.0);
    REQUIRE(gate->stopRequests.load() == stopsBefore);
    REQUIRE(gate->seekCalls.load() == 0);
    REQUIRE_FALSE(engine.lastError().empty());
    engine.stopIqRecording();
    engine.stopAudioRecording();
    REQUIRE(engine.seek(2.0));
    REQUIRE(engine.running());
    REQUIRE(engine.positionSeconds() >= 2.0);
    REQUIRE(gate->seekCalls.load() == 1);
    engine.stop();
}

TEST_CASE("Stop cancels a blocked read even when IQ recording is waiting to start", "[engine][recording]") {
    EngineTemp files;
    auto source = std::make_unique<GatedSource>();
    auto* gate = source.get();
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    REQUIRE(engine.start(false));
    REQUIRE(waitUntil([&] { return gate->readsEntered.load() == 1; }));
    std::promise<void> requested;
    auto recording = std::async(std::launch::async, [&] {
        requested.set_value();
        return engine.startIqRecording(files.path("cancel.wav"));
    });
    requested.get_future().wait();
    const bool waiting = recording.wait_for(std::chrono::milliseconds(20)) == std::future_status::timeout;
    auto stopped = std::async(std::launch::async, [&] { engine.stop(); });
    const bool responsive = stopped.wait_for(std::chrono::milliseconds(500)) == std::future_status::ready;
    if (!responsive) gate->release(1); // Let both futures unwind even if this regression returns.
    stopped.get();
    (void)recording.get();
    REQUIRE(waiting);
    REQUIRE(responsive);
    REQUIRE_FALSE(engine.running());
    REQUIRE_FALSE(engine.stats().iqRecording);
}

TEST_CASE("IQ recording accepts finite PPM changes and avoids redundant device writes", "[engine][recording]") {
    EngineTemp files;
    auto source = std::make_unique<GatedSource>();
    auto* gate = source.get();
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    REQUIRE(engine.setFrequencyCorrection(12.0));
    REQUIRE(engine.startIqRecording(files.path("ppm.wav")));
    const auto callsBefore = gate->correctionCalls.load();
    REQUIRE(engine.setFrequencyCorrection(12.0));
    REQUIRE(gate->correctionCalls.load() == callsBefore);
    REQUIRE(engine.setFrequencyCorrection(13.0));
    REQUIRE_FALSE(engine.setFrequencyCorrection(std::numeric_limits<double>::quiet_NaN()));
    REQUIRE(gate->correction.load() == 13.0);
    REQUIRE(gate->correctionCalls.load() == callsBefore + 1);
    REQUIRE(engine.stats().iqRecording);
    REQUIRE(!engine.lastError().empty());
    engine.stopIqRecording();
    REQUIRE(engine.setFrequencyCorrection(13.0));
    REQUIRE(gate->correction.load() == 13.0);
}

TEST_CASE("Concurrent PPM control and IQ start preserve one coherent recording setting", "[engine][recording]") {
    EngineTemp files;
    auto source = std::make_unique<GatedSource>();
    auto* gate = source.get();
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    REQUIRE(engine.start(false));
    REQUIRE(waitUntil([&] { return gate->readsEntered.load() == 1; }));
    std::atomic<unsigned> requested{0};
    auto recording = std::async(std::launch::async, [&] {
        ++requested;
        return engine.startIqRecording(files.path("ppm-race.wav"));
    });
    auto correction = std::async(std::launch::async, [&] {
        ++requested; return engine.setFrequencyCorrection(15.0);
    });
    REQUIRE(waitUntil([&] { return requested.load() == 2; }));
    // The scheduler may serialize the two commands in either order. Release
    // reads as needed. Each nonempty segment must agree with its own RF header.
    const bool responsive = waitUntil([&] {
        gate->release(gate->readsEntered.load());
        return recording.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready
            && correction.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready;
    }, std::chrono::milliseconds(500));
    if (!responsive) engine.stop();
    const bool started = recording.get();
    const bool changed = correction.get();
    engine.stop();
    REQUIRE(responsive);
    REQUIRE(started);
    REQUIRE(gate->correctionCalls.load() == (changed ? 1u : 0u));
    std::ifstream metadata(files.path("ppm-race.wav.json"), std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(metadata), std::istreambuf_iterator<char>()};
    const auto key = text.find("\"frequency_correction_ppm\"");
    REQUIRE(key != std::string::npos);
    const auto value = std::stod(text.substr(text.find(':', key) + 1));
    REQUIRE(changed);
    REQUIRE(gate->correction.load() == 15.0);
    REQUIRE((value == 0.0 || value == 15.0));
    WavIqSource first(files.path("ppm-race.wav"), false, false);
    if (first.isOpen()) REQUIRE(first.info().recordedRf->ppm == value);
}

TEST_CASE("Processed audio recording is independent of listening volume and mute", "[engine][plugin][recording]") {
    EngineTemp files;
    PluginManager plugins;
    REQUIRE(plugins.scan(std::filesystem::path(SDRX_DEMO_PLUGIN).parent_path()) >= 1);
    std::vector<float> reference;
    const double volumes[] = {1.0, 0.25, 0.0};
    const char* names[] = {"loud.wav", "quiet.wav", "muted.wav"};
    for (int run = 0; run < 3; ++run) {
        DemodParams params;
        params.volume = volumes[run];
        params.squelchDb = -140;
        ReceiverEngine engine(std::make_unique<FiniteDemoSource>(), {}, params, &plugins);
        REQUIRE_FALSE(engine.pluginsEnabled());
        engine.setPluginsEnabled(true);
        const auto path = files.path(names[run]);
        REQUIRE(engine.startAudioRecording(path));
        REQUIRE(engine.start(false));
        REQUIRE(waitUntil([&] { return !engine.running(); }));
        REQUIRE(engine.stats().samplesRead == 240000);
        engine.stop();
        const auto audio = readMonoWav(path);
        REQUIRE(audio.size() > 24000);
        REQUIRE(tailRms(audio) > 0.001);
        REQUIRE(std::all_of(audio.begin(), audio.end(), [](float sample) {
            return std::isfinite(sample) && std::abs(sample) <= 1.0f;
        }));
        if (run == 0) reference = audio;
        else REQUIRE(audio == reference);
    }
}

TEST_CASE("Listening gain ramps over five milliseconds across DSP blocks", "[engine][audio]") {
    constexpr std::size_t ramp = 240; // 5 ms at 48 kHz.
    MonitorGain whole, split;
    std::vector<float> a(ramp, 1.0f), b(ramp, 1.0f);
    whole.setTarget(1.0f);
    split.setTarget(1.0f);
    whole.process(a.data(), a.size());
    split.process(b.data(), 79);
    split.setTarget(1.0f); // Repeated target must not restart a partly completed ramp.
    split.process(b.data() + 79, b.size() - 79);
    REQUIRE(a == b);
    REQUIRE(a.front() == Catch::Approx(1.0 / ramp));
    REQUIRE(a.back() == 1.0f);
    for (std::size_t i = 1; i < a.size(); ++i)
        REQUIRE(a[i] - a[i - 1] == Catch::Approx(1.0 / ramp).margin(0.000001));

    whole.setTarget(0.0f);
    std::fill(a.begin(), a.end(), 1.0f);
    whole.process(a.data(), a.size());
    REQUIRE(a.front() == Catch::Approx(1.0 - 1.0 / ramp));
    REQUIRE(a.back() == 0.0f);
    float silence = 1.0f;
    whole.process(&silence, 1);
    REQUIRE(silence == 0.0f);

    whole.setTarget(1.5f);
    std::vector<float> unsafe(ramp + 3, 10.0f);
    unsafe[ramp] = std::numeric_limits<float>::quiet_NaN();
    unsafe[ramp + 1] = std::numeric_limits<float>::infinity();
    whole.process(unsafe.data(), unsafe.size());
    REQUIRE(unsafe[ramp] == 0.0f);
    REQUIRE(unsafe[ramp + 1] == 0.0f);
    REQUIRE(unsafe.back() == 1.0f);
}

TEST_CASE("Unavailable hardware never creates a generated sample source", "[engine][soapy]") {
    if (SoapySource::available()) {
        SUCCEED("Hardware behavior requires an attached device; no-Soapy fallback tested in builds without Soapy");
        return;
    }
    std::string error;
    REQUIRE(SoapySource::enumerate(&error).empty());
    REQUIRE_FALSE(error.empty());
    SoapySource hardware;
    REQUIRE_FALSE(hardware.isOpen());
    REQUIRE(hardware.info().type == "soapy");
    REQUIRE_FALSE(hardware.start(&error));
    REQUIRE_FALSE(error.empty());
    cf32 sample;
    REQUIRE(hardware.read(&sample, 1) < 0);
}

