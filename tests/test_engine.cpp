#include "core/ReceiverEngine.h"
#include "analysis/AnalysisEngine.h"
#include "audio/AudioStreamBus.h"
#include "audio/AudioClip.h"
#include "audio/TapRecorder.h"
#include "core/StreamSequence.h"
#include "core/BurstCapture.h"
#include <random>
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
namespace sdrx {
struct ReceiverTestAccess {
    static auto stallDsp(ReceiverEngine& engine){return std::unique_lock(engine.effectMutex_);}
};
}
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
    explicit GatedSource(double rate = 240000) { info_.sampleRate = rate; }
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

TEST_CASE("A blocked demodulator discards old LO data and resets exactly at marked RF boundaries","[engine][gaps]") {
    struct ToneSource final: ISampleSource {
        SourceInfo format{"tone","test",48000,100e6};
        std::atomic<unsigned> permit{0};
        unsigned block=0;
        SampleGap gap;
        const SourceInfo& info() const override {return format;}
        bool setCenterFrequency(double hz) override {format.centerFrequency=hz;return true;}
        bool setFrequencyCorrection(double) override {return true;}
        std::optional<SampleGap> lastReadGap() const override {return gap;}
        std::ptrdiff_t read(cf32* dst,size_t n) override {
            if (block>=permit) return 0;
            ++block; gap={};
            if (block==18) gap.add(Gap::NetworkPacket,111,1);
            if (block==22) gap.add(Gap::Device);
            for (size_t i=0;i<n;++i) dst[i]=std::polar(.5f,float((format.centerFrequency==100e6 ? 1 : -1)*kTwoPi*i/32));
            return std::ptrdiff_t(n);
        }
    };
    EngineTemp tmp;
    auto src=std::make_unique<ToneSource>(); auto* raw=src.get();
    SpectrumConfig spec; spec.fftSize=512; spec.maxFrameRate=0;
    DemodParams p; p.mode=DemodMode::Am; p.bandwidthHz=8000; p.offsetHz=0; p.tunedHz=100e6;
    std::atomic<std::uint64_t> newFrames{0},badPeaks{0};
    auto feed=std::make_shared<ReceiverBroadcast>(); auto audio=feed->audio.subscribe();
    auto afc=std::make_shared<radio::NativeChannel>(radio::RxKind::Afc);
    ReceiverEngine engine(std::move(src),spec,p,nullptr);
    engine.setBroadcast(feed); REQUIRE(engine.setNativeChannel(0,afc));
    engine.setFrameCallback([&](auto frame){
        if (frame->centerFrequency==101e6) {
            if (frame->peakBin!=240 || frame->sampleStart<12*960 || frame->sampleEnd-frame->sampleStart!=512) ++badPeaks;
            ++newFrames;
        }
    });
    auto stall=ReceiverTestAccess::stallDsp(engine);
    REQUIRE(engine.start(false)); raw->permit=12;
    REQUIRE(waitUntil([&]{return engine.stats().samplesRead==12*960;}));
    REQUIRE(engine.setCenterFrequency(101e6)); REQUIRE(engine.setFrequencyCorrection(7));
    engine.setPreroll(1,AudioRoute::Mix);
    const auto file=tmp.path("after.wav");
    REQUIRE(engine.startIqRecording(file));
    stall.unlock(); raw->permit=26;
    REQUIRE(waitUntil([&]{return engine.stats().samplesRead==26*960 && engine.stats().dspResets>=3 && newFrames>0;}));
    std::uint64_t skipped=0;
    bool known=false,unknown=false;
    for (unsigned seq=13;seq<=26;++seq) {
        auto b=audio->read(std::chrono::milliseconds(800),skipped);
        REQUIRE(b); REQUIRE(skipped==0);
        CHECK(b->rf.sequence==seq); CHECK(b->rf.centerHz==101e6); CHECK(b->rf.ppm==7);
        CHECK(b->rf.sourceIndex==std::uint64_t((seq-1)*960+(seq>=18 ? 111 : 0)));
        CHECK(b->inputCount==960); CHECK(b->inputRate==48000);
        if (seq==18) known=b->rf.gap.samples==111 && !b->rf.gap.unknown;
        if (seq==22) unknown=b->rf.gap.unknown && !b->rf.indexExact;
    }
    CHECK(afc->reading().frequency==101e6);
    engine.stop();
    CHECK(known); CHECK(unknown); CHECK(badPeaks==0);
    CHECK(engine.stats().staleIq==12*960);
    WavIqSource wav(file,false,false);
    REQUIRE(wav.isOpen()); CHECK(wav.info().centerFrequency==101e6);
    cf32 first[2]; REQUIRE(wav.read(first,2)==2);
    CHECK(first[1].imag()<-.09f);
}
TEST_CASE("Doppler tracking preserves the IF already being read and fences a station change","[engine][mission][doppler]") {
    auto source=std::make_unique<GatedSource>(125000);
    auto* gate=source.get();
    DemodParams p;
    p.mode=DemodMode::Raw; p.bandwidthHz=40000; p.offsetHz=10000; p.tunedHz=100010000;
    auto image=std::make_shared<radio::NativeChannel>(radio::RxKind::Apt);
    image->followDoppler(true);
    ReceiverEngine engine(std::move(source),{},p,nullptr);
    REQUIRE(engine.setNativeChannel(0,image));
    REQUIRE(engine.start(false));
    gate->release(1);
    REQUIRE(waitUntil([&]{return gate->readsEntered>=2 && image->reading().samples==2500;}));

    // Read 2 has already started at the old frequency. Apply the correction
    // on read 3, keeping the data and sample clock of both blocks.
    const auto original=p.tunedHz;
    p.tunedHz-=64; p.offsetHz-=64;
    engine.setDemodParams(p);
    gate->release(2);
    REQUIRE(waitUntil([&]{return gate->readsEntered>=3 && image->reading().samples==5000;}));
    CHECK(image->reading().frequency==original);
    gate->release(3);
    REQUIRE(waitUntil([&]{return gate->readsEntered>=4 && image->reading().samples==7500;}));
    CHECK(image->reading().frequency==p.tunedHz);
    CHECK(engine.stats().staleIq==0);
    CHECK(engine.stats().dspResets==0);

    p.tunedHz-=25000; p.offsetHz-=25000;
    engine.setDemodParams(p);
    gate->release(5);
    REQUIRE(waitUntil([&]{return image->reading().frequency==p.tunedHz && image->reading().samples==2500;}));
    CHECK(engine.stats().staleIq==2500);
    CHECK(engine.stats().dspResets==1);
    engine.stop();
}
TEST_CASE("Changing B under backlog cannot close or truncate an independent file receiver on A","[engine][gaps]") {
    EngineTemp tmp;
    auto source=std::make_unique<GatedSource>(48000);
    auto* gate=source.get();
    DemodParams params;
    params.mode=DemodMode::Am; params.offsetHz=0; params.bandwidthHz=6000; params.tunedHz=100e6;
    ReceiverEngine engine(std::move(source),{},params,nullptr);
    auto feeds=std::make_shared<ReceiverBroadcast>();
    auto audio=feeds->audio.subscribe();
    engine.setBroadcast(feeds);
    auto file=std::make_shared<radio::NativeChannel>(radio::RxKind::File,45.45,170,false,tmp.path("a.wav"));
    REQUIRE(engine.setNativeChannel(0,file));
    params.offsetHz=10000; params.tunedHz=100010000;
    REQUIRE(engine.setChannelParams(1,params)); engine.enableChannel(1,true);
    auto stall=ReceiverTestAccess::stallDsp(engine);
    REQUIRE(engine.start(false));
    gate->release(12);
    REQUIRE(waitUntil([&]{return gate->readsEntered>=13 && file->reading().samples>0;}));
    params.offsetHz=-10000; params.tunedHz=99990000;
    REQUIRE(engine.setChannelParams(1,params));
    CHECK(engine.stats().channels[1].receiving);
    CHECK(engine.stats().channels[1].powerDb==-200);
    auto afc=std::make_shared<radio::NativeChannel>(radio::RxKind::Afc);
    REQUIRE(engine.setNativeChannel(1,afc));
    stall.unlock();
    gate->release(18);
    for (unsigned i=1;i<=18;++i) {
        std::uint64_t skipped=0;
        const auto block=audio->read(std::chrono::milliseconds(600),skipped);
        REQUIRE(block);
        CHECK(block->rf.sequence==i);
        CHECK_FALSE(block->rf.gap);
    }
    const auto captured=file->reading();
    const auto aux=afc->reading();
    CHECK(captured.samples>0);
    CHECK(std::abs(captured.samples-captured.rate*.36)<3.);
    CHECK(std::abs(aux.samples-aux.rate*.10)<3.);
    CHECK(aux.frequency==params.tunedHz);
    CHECK(engine.stats().staleIq==0);
    CHECK(engine.stats().dspResets==0);
    engine.stop();
    WavIqSource saved(tmp.path("a.wav"),false,false);
    REQUIRE(saved.isOpen());
    CHECK(std::abs(saved.durationSeconds()-.36)<.0001);
}

TEST_CASE("Instant replay ring advances the original hardware timestamp and sample index exactly","[engine][gaps]") {
    IqHistory history(.01); history.enable(true);
    RfBlockState rf{100e6,-2,1700000000000000123LL,5000,1,7};
    rf.gap.add(Gap::Device); rf.indexExact=false; rf.gainDb=19.7;
    rf.processing.invertSpectrum=true;
    std::vector<cf32> block(37,{.1f,0});
    for (unsigned i=0;i<20;++i) history.push(block,44100,100e6,advanceRf(rf,i*37,44100));
    const auto clip=history.snapshot();
    REQUIRE(clip.iq.size()==441);
    REQUIRE(clip.first);
    CHECK(clip.first->sourceIndex==5299);
    CHECK(clip.first->deviceTimeNs==*rf.deviceTimeNs+std::llround(299.e9/44100));
    CHECK(clip.first->gainDb==19.7);
    CHECK(clip.first->processing.invertSpectrum);
    CHECK_FALSE(clip.first->gap);
    CHECK_FALSE(clip.first->indexExact);
    rf.gap.add(Gap::NetworkPacket,20);
    history.push(block,44100,100e6,rf);
    const auto fresh=history.snapshot();
    REQUIRE(fresh.iq.size()==37);
    REQUIRE(fresh.first);
    CHECK(fresh.first->gap.has(Gap::NetworkPacket));
}

TEST_CASE("Burst capture keeps short AM onsets and has an independent monotonic deadline","[engine][burst]") {
    EngineTemp tmp;
    std::atomic<int> elapsedMs{0};
    DemodParams p;
    p.mode=DemodMode::Am; p.bandwidthHz=10000; p.volume=1; p.squelchEnabled=p.snrSquelch=false;
    constexpr int rate=240000;
    BurstCapture capture(tmp.directory,p,rate,100e6,18,1,[&] {
        return BurstCapture::Clock::time_point{}+std::chrono::milliseconds(elapsedMs.load());
    });
    std::mt19937 random(321);
    std::uniform_real_distribution<float> noise(-.0003f,.0003f);
    std::uint64_t index=0,sequence=0;
    auto feed=[&](int blocks,bool signal) {
        std::vector<cf32> b(rate/100);
        while (blocks-->0) {
            for (std::size_t i=0;i<b.size();++i) {
                b[i]={noise(random),noise(random)};
                if (signal) b[i]+=std::polar(.45f+.25f*float(std::cos(kTwoPi*i/240)),float(kTwoPi*(i%8)/8));
            }
            capture.push(b,rate,{100e6,0,{},index,++sequence,1});
            index+=b.size();
        }
        REQUIRE(waitUntil([&]{auto s=capture.status();return s.input==index || !s.error.empty();}));
        auto status=capture.status();
        INFO(status.error);
        REQUIRE(status.error.empty());
        REQUIRE(status.dropped==0);
    };
    feed(70,false);
    const auto onset=index;
    feed(5,true);
    const auto active=capture.status();
    REQUIRE(active.count==1);
    REQUIRE(active.active.size()==1);
    CHECK(std::abs(active.active.front()-100030000.)<250.);
    CHECK(active.lastFirst<onset);
    CHECK(active.lastTrigger>=onset);
    CHECK(active.lastTrigger-onset<rate/100);
    SECTION("1.3 seconds of real absence ends the capture with pre-trigger audio intact") {
        feed(128,false);
        REQUIRE(capture.status().active.size()==1);
        feed(3,false);
        CHECK(capture.status().active.empty());
        CHECK(capture.status().count==1);
        const auto size=std::filesystem::file_size(active.file);
        REQUIRE(size>2*48000*1.43);
        CHECK(size<2*48000*1.49);
        std::ifstream wave(active.file,std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(wave)),{});
        const auto data=bytes.find("data");
        REQUIRE(data!=std::string::npos);
        const auto first=data+8+2*((onset-active.lastFirst)*48000/rate);
        double energy=0;
        for (auto i=first+2*240;i<first+2*960;i+=2) {
            auto sample=std::int16_t((std::uint8_t(bytes[i+1])<<8)|std::uint8_t(bytes[i]));
            energy+=double(sample)*sample;
        }
        CHECK(energy>720*100.*100.);
    }
    SECTION("No new frames never implies silence but the 60 second limit still applies") {
        feed(20,true);
        elapsedMs=59999;
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
        REQUIRE(capture.status().active.size()==1);
        elapsedMs=60000;
        REQUIRE(waitUntil([&]{return capture.status().active.empty();},std::chrono::milliseconds(300)));
        feed(10,true);
        CHECK(capture.status().count==1);
        CHECK(capture.status().active.empty());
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

TEST_CASE("A slow spectrum keeps a measured frame rate between FFTs", "[engine][fft]") {
    SpectrumConfig config;
    config.maxFrameRate = .75;
    ReceiverEngine engine(std::make_unique<DemoSource>(DemoMode::NfmTone, 240000, true), config, {}, nullptr);
    REQUIRE(engine.start(false));
    REQUIRE(waitUntil([&] { return engine.stats().spectrumFrames >= 2; }));
    const double rate = engine.stats().fftFps;
    REQUIRE(rate == Catch::Approx(.75).margin(.10));
    std::this_thread::sleep_for(std::chrono::milliseconds(630));
    REQUIRE(engine.stats().fftFps == Catch::Approx(.75).margin(.10));
    engine.stop();
    REQUIRE(engine.stats().fftFps == 0.);
}

TEST_CASE("Spectrum throughput counts completed frames across rapid retunes", "[engine][fft]") {
    ReceiverEngine engine(std::make_unique<DemoSource>(DemoMode::NfmTone, 240000, true), {}, {}, nullptr);
    REQUIRE(engine.start(false));
    for (int i = 0; i < 9; ++i) {
        const auto before = engine.stats().spectrumFrames;
        REQUIRE(engine.setCenterFrequency(100000000. + (i % 2) * 40000.));
        REQUIRE(waitUntil([&] { return engine.stats().spectrumFrames > before; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(75));
    }
    REQUIRE(engine.stats().fftFps > 0.);
    engine.stop();
}

TEST_CASE("A running source that stops delivering IQ cannot show a live FFT rate forever", "[engine][fft]") {
    auto source = std::make_unique<GatedSource>();
    auto* gate = source.get();
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    REQUIRE(engine.start(false));
    gate->release(1);
    REQUIRE(waitUntil([&] { return engine.stats().spectrumFrames == 1; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    gate->release(4);
    REQUIRE(waitUntil([&] { return engine.stats().spectrumFrames == 4 && engine.stats().fftFps > 0.; }));
    REQUIRE(waitUntil([&] { return engine.stats().fftFps == 0.; }));
    REQUIRE(engine.running());
    engine.stop();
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

TEST_CASE("Spectrum keeps a USB burst and accounts for skipped windows on sustained backlog", "[engine][fft]") {
    for (unsigned blocks : {16u, 48u}) {
        auto source = std::make_unique<GatedSource>(2048000);
        auto* gate = source.get();
        std::promise<void> release;
        auto proceed = release.get_future();
        std::atomic_uint64_t latest{0};
        ReceiverEngine engine(std::move(source), {4096,WindowType::Rectangular,0.f}, {}, nullptr);
        struct Unlock { std::promise<void>* p; ~Unlock(){ if(p) p->set_value(); } } unlock{&release};
        engine.setFrameCallback([&](auto f) {
            latest = f->sampleEnd;
            if (f->sequence == 1) proceed.wait();
        });
        REQUIRE(engine.start(false));
        gate->release(1);
        REQUIRE(waitUntil([&] { return latest == 4096; }));
        gate->release(1 + blocks);
        REQUIRE(waitUntil([&] { return gate->readsEntered >= 2 + blocks; }));
        release.set_value();
        unlock.p = nullptr;
        REQUIRE(waitUntil([&] { return latest == (1 + blocks) * 4096; }));
        auto stats = engine.stats();
        REQUIRE(stats.spectrumQueueDropped == 0);
        REQUIRE(stats.spectrumFrames + stats.skippedFftWindows == 1 + blocks);
        REQUIRE(stats.skippedFftWindows == (blocks == 16 ? 0 : 16));
        engine.stop();
    }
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


TEST_CASE("Independent audio endpoints follow clock drift with bounded correction and refill after stalls","[engine][audio][clock]") {
    constexpr unsigned rate=48000, frames=480;
    std::array<float,rate/1000> wave{};
    for (unsigned i=0;i<wave.size();++i) wave[i]=float(.7*std::sin(kTwoPi*i/wave.size()));
    for (int skew:{50,100,200}) {
        CAPTURE(skew);
        struct Endpoint {
            SpscRingBuffer<float> ring{32768};
            MonitorBuffer monitor;
            std::array<float,2*(frames+2)> input{},output{};
            std::size_t phase=0;
            double excess=0,peak=0;
            float prev=0;
            bool ok=true;
        } endpoints[2];
        for (auto& ep:endpoints) {
            std::vector<float> initial(2*(3840-frames));
            for (std::size_t i=0;i<initial.size();i+=2) {
                initial[i]=wave[ep.phase++%wave.size()]; initial[i+1]=-initial[i];
            }
            ep.ring.write(initial.data(),initial.size());
        }
        for (int tick=0;tick<16000;++tick) for(int id:{0,1}) {
            auto& ep=endpoints[id];
            ep.excess+=frames*(1+(id ? -skew:skew)*1.e-6);
            const auto n=std::size_t(ep.excess); ep.excess-=n;
            for (std::size_t i=0;i<n;++i) {
                ep.input[i*2]=wave[ep.phase++%wave.size()]; ep.input[i*2+1]=-ep.input[i*2];
            }
            ep.ok&=ep.ring.write(ep.input.data(),n*2)==n*2;
            ep.ok&=ep.monitor.render(ep.ring,ep.output.data(),frames,2,rate,80);
            ep.ok&=std::abs(ep.monitor.ppm)<=MonitorBuffer::limitPpm;
            for (std::size_t i=0;i<frames;++i) {
                ep.peak=std::max(ep.peak,std::abs(double(ep.output[i*2]-ep.prev)));
                ep.prev=ep.output[i*2];
                ep.ok&=ep.prev==-ep.output[i*2+1];
            }
        }
        for (int id:{0,1}) {
            auto& ep=endpoints[id];
            CAPTURE(ep.monitor.ppm,ep.peak,ep.monitor.refills,ep.ring.readAvailable());
            CHECK(ep.ok);
            CHECK(ep.peak<.1);
            CHECK(ep.monitor.refills==0);
            CHECK(std::abs(ep.monitor.ppm-(id ? -skew:skew))<8.);
            CHECK(std::abs(double(ep.ring.readAvailable())/2-(3840-frames))<32.);
            for (int i=0;i<12;++i) ep.monitor.render(ep.ring,ep.output.data(),frames,2,rate,80);
            CHECK(ep.monitor.refills==1);
            CHECK_FALSE(ep.monitor.primed);
            CHECK(ep.monitor.ppm==0.);
            for (int i=0;i<8;++i) ep.ring.write(ep.input.data(),2*frames);
            CHECK(ep.monitor.render(ep.ring,ep.output.data(),frames,2,rate,80));
            CHECK(ep.monitor.primed);
            CHECK(ep.output[0]==0.f);
        }
    }
}

TEST_CASE("Pinned history pages survive rotation, retuning and disabling the live history","[engine][gaps]") {
    IqHistory history(1);history.enable(true);
    RfBlockState rf{90e6,0,1234,0};
    std::vector<cf32> values(72001);
    for(std::size_t i=0;i<values.size();++i) values[i]=cf32(float(i),-.25f);
    std::vector<IqHistory::Frozen> clips;
    for (std::size_t i=0;i<values.size();) {
        auto n=std::min<std::size_t>(4001,values.size()-i);
        history.push(std::span(values).subspan(i,n),16000,90e6,advanceRf(rf,i,16000));
        clips.push_back(history.freeze());i+=n;
    }
    history.enable(false);
    for(auto& pinned:clips) {
        auto clip=pinned.copy();REQUIRE(clip.first);REQUIRE(clip.first->sourceIndex);
        const auto start=*clip.first->sourceIndex;
        REQUIRE(clip.iq.size()<=16000);REQUIRE(clip.iq.size()+start<=values.size());
        CHECK(std::equal(clip.iq.begin(),clip.iq.end(),values.begin()+start));
    }
}

TEST_CASE("IQ sequence tracking isolates resets, late UDP, wraps and variable frames","[gaps][network]") {
    IqSequence udp(IqSequence::Format::NetSdr16),tcp(IqSequence::Format::Spy32);
    CHECK(udp.next(65535,256).accept);CHECK_FALSE(udp.next(1,256).gap);
    CHECK_FALSE(udp.next(65535,256).accept);
    auto loss=udp.next(4,256).gap;
    CHECK(loss.frames==2);CHECK(loss.samples==512);CHECK_FALSE(loss.unknown);
    CHECK_FALSE(udp.next(4,128).accept);
    auto shorter=udp.next(7,128).gap;
    CHECK(shorter.unknown);CHECK(shorter.frames==2);CHECK(!shorter.samples);
    CHECK(udp.next(9,128).gap.unknown);
    CHECK_FALSE(udp.next(0,128).accept);CHECK(udp.next(1,128).gap.has(Gap::SenderRestart));
    CHECK(tcp.next(0xffffffffu,100).accept);CHECK_FALSE(tcp.next(0,100).gap);
    CHECK(tcp.next(0,100).accept);
    CHECK(tcp.next(5,100).gap.unknown);
    CHECK(tcp.next(0,100).gap.has(Gap::SenderRestart));
    tcp.reset();CHECK_FALSE(tcp.next(500,100).gap);
}

TEST_CASE("Source markers identify only the samples actually consumed","[timing][monitor]") {
    InputMarks marks;
    marks.append(0,7,100);
    marks.append(7,13,200);
    REQUIRE(marks.contiguous(0,4096)==7);
    CHECK(marks.consumeThrough(4)==100);
    REQUIRE(marks.contiguous(4,4096)==3);
    CHECK(marks.consumeThrough(8)==200);
    CHECK(marks.consumeThrough(20)==200);
    CHECK(marks.consumeThrough(21)==0);
    marks.append(28,2,300);
    CHECK(marks.contiguous(21,4096)==7);
    CHECK(marks.consumeThrough(28)==0);
    CHECK(marks.consumeThrough(30)==300);
    for (int i=0;i<5000;++i) marks.append(30+i,1,100+i);
    CHECK(marks.consumeThrough(5030)==0);
    marks.append(5030,10,6000);
    CHECK(marks.consumeThrough(5040)==6000);
    marks.reset();CHECK(marks.consumeThrough(5040)==0);
    LatencyWindow times;
    times.observe(0,10000);times.observe(30,12);
    CHECK(times.stats().total==0);
    for (int i=1;i<=600;++i) times.observe(1,1000000LL*i+1);
    const auto stats=times.stats();
    CHECK(stats.total==600);CHECK(stats.samples==512);CHECK(stats.spanMs==511);
    CHECK(stats.p50Ms==344);CHECK(stats.p95Ms==575);CHECK(stats.p99Ms==595);CHECK(stats.maxMs==600);
    times.reset();CHECK(times.stats().samples==0);
}

TEST_CASE("Spectrum cadence uses recent unique swaps across millisecond rollover","[timing][cadence]") {
    LatencyWindow swaps;
    constexpr std::int64_t start = (std::int64_t(UINT32_MAX) - 25) * 1000000;
    for (int ms : {-3000, 0, 16, 33, 50, 67, 100})
        swaps.observe(start + ms * 1000000LL - 1000, start + ms * 1000000LL);
    auto active = swaps.recentCadence(start + 105000000);
    CHECK(active.fps == 50);
    CHECK(active.gapP95Ms == 33);
    CHECK(active.gapMaxMs == 33);
    CHECK(swaps.recentCadence(start + 2200000000LL).fps == 0);
    swaps.reset();
    for (int i = 0; i < 600; ++i) swaps.observe(1, start + i * 5000000LL);
    const auto full = swaps.recentCadence(start + 3000000000LL);
    CHECK(full.fps == 200);
    CHECK(full.gapMaxMs == 5);
}

TEST_CASE("An idle spectrum resumes without counting the previous session or stale redraws","[timing][cadence-resume]") {
    SpectrumTiming timing;
    const auto now = monotonicNs();
    timing.presented.observe(1, now - 4000000000LL);
    timing.presented.observe(1, now - 3000000000LL);
    timing.swapped(now);
    timing.swapped(now);
    timing.swapped(now - 1);
    CHECK(timing.presented.stats().total == 3);
    CHECK(timing.presented.recentCadence().fps == 0);
    const auto resume = monotonicNs() + 3000000000LL;
    timing.presented.observe(resume, resume + 17000000);
    timing.presented.observe(resume, resume + 34000000);
    const auto active = timing.presented.recentCadence(resume + 34000000);
    CHECK(active.gapMaxMs == 17);
    CHECK(active.fps == 1000. / 17.);
}

TEST_CASE("Receiver sessions keep clocks, queues and rendered frames independent","[timing][engine]") {
    SpectrumConfig config;config.fftSize=4096;config.gpuFft=false;
    ReceiverEngine a(std::make_unique<DemoSource>(DemoMode::AmTone,240000,true),config,{},nullptr);
    ReceiverEngine b(std::make_unique<DemoSource>(DemoMode::NfmTone,480000,true),config,{},nullptr);
    std::atomic<std::shared_ptr<SpectrumTiming>> session;
    a.setFrameCallback([&](SpectrumFrameLease frame) {
        session.store(frame->timing);
        frame->timing->swapped(frame->inputNs);
        frame->timing->swapped(frame->inputNs);
    });
    REQUIRE(a.start(false)); REQUIRE(b.start(false));
    REQUIRE(waitUntil([&]{return a.stats().presentation.samples>5 && b.stats().fftPublication.samples>5;}));
    a.stop();const auto left=a.stats(),right=b.stats();
    REQUIRE(left.receiverId!=right.receiverId);
    CHECK(left.source.sampleRate==240000);CHECK(right.source.sampleRate==480000);
    CHECK_FALSE(left.running);CHECK(right.running);
    CHECK(left.fftPublication.total==left.spectrumFrames);
    CHECK(left.presentation.total==left.fftPublication.total);
    CHECK(left.presentation.p99Ms>=left.fftPublication.p99Ms);
    CHECK(right.presentation.samples==0);CHECK(right.dspHeadroomMs>0);CHECK(right.spectrumHeadroomMs>0);
    CHECK_FALSE(left.monitor.running);CHECK(left.monitor.callback.total==0);
    REQUIRE(waitUntil([&]{return b.stats().spectrumFrames>=right.spectrumFrames+3;}));
    CHECK(a.stats().spectrumFrames==left.spectrumFrames);
    CHECK(a.stats().elapsedSeconds==left.elapsedSeconds);
    auto previous=session.load();
    a.setFrameCallback({});
    REQUIRE(a.start(false));
    previous->swapped(monotonicNs());
    REQUIRE(waitUntil([&]{return a.stats().fftPublication.samples>=1;}));
    CHECK(a.stats().receiverId==left.receiverId);
    CHECK(a.stats().presentation.total==0);
    a.stop();b.stop();
}


TEST_CASE("Idle FFT frame accounting follows actual allocations across receivers","[timing][fft]") {
    const auto initial=SpectrumFramePool::idleBytes();
    {
        std::array<SpectrumFramePool,4> windows;
        for (auto& pool:windows) {
            auto a=pool.acquire(),b=pool.acquire();
            for (auto* frame:{a.get(),b.get()}) {
                frame->db.reserve(1u<<22);
                frame->rawDb.reserve(1u<<22);
                frame->timing=std::make_shared<SpectrumTiming>();
            }
        }
        REQUIRE(SpectrumFramePool::idleBytes()<=SpectrumFramePool::maxIdleBytes);
        const auto cached=SpectrumFramePool::idleBytes();
        CHECK(cached>initial);
        auto reused=windows[0].acquire();
        CHECK_FALSE(reused->timing);
        CHECK(SpectrumFramePool::idleBytes()+reused->storageBytes()==cached);
    }
    CHECK(SpectrumFramePool::idleBytes()==initial);
}

TEST_CASE("Demodulator exposes detector, post-filter and AGC without changing playback", "[audio][engine]") {
    DemodParams p;
    p.offsetHz = 0;
    p.squelchEnabled = false;
    p.audioFilter = true;
    p.audioHighpassHz = 100;
    p.audioLowpassHz = 1000;
    p.deemphasis = false;
    p.agc = true;
    Demodulator probed(240000, p), plain(240000, p);
    std::vector<cf32> iq(4093);
    std::vector<float> a(2048), b(2048), c(2048), reference, out;
    AudioTaps taps{a,b,c};
    double phase = 0, detector = 0, filtered = 0, controlled = 0;
    for (int block = 0; block < 40; ++block) {
        for (std::size_t k = 0; k < iq.size(); ++k) {
            phase += kTwoPi*1800./240000.*std::sin(kTwoPi*3000.*(k+block*iq.size())/240000.);
            iq[k] = std::polar(.3f, float(phase));
        }
        // Attach after a fractional resampling block, detach and attach again.
        const bool active = block >= 2 && block != 13;
        probed.processStereo(iq.data(), iq.size(), out, p, active ? &taps : nullptr);
        plain.processStereo(iq.data(), iq.size(), reference, p);
        REQUIRE(out == reference);
        if (!active) continue;
        REQUIRE(taps.valid);
        REQUIRE(taps.samples == out.size());
        REQUIRE(std::equal(out.begin(),out.end(),c.begin()));
        if (block < 25) continue;
        for (std::size_t k = 0; k < out.size(); ++k) {
            detector += a[k]*a[k];
            filtered += b[k]*b[k];
            controlled += c[k]*c[k];
        }
    }
    CHECK(detector > 6*filtered);
    CHECK(filtered > 1.);
    CHECK(std::abs(controlled-filtered) > .2*filtered);
}

TEST_CASE("A full analysis queue does not change listener, recording or network gain", "[audio][engine]") {
    audio::AudioStream port(1);
    port.subscribe({audio::Tap::Monitor});
    AudioStreamBus bus(&port);
    std::vector<float> mix(2048, .25f), vfo(2048, .5f);
    unsigned records=0, packets=0, writes=0;
    for (int i = 0; i < 10; ++i) {
        bus.begin(false);
        bus.channel(0, vfo, false, false);
        bus.publish(mix, AudioRoute::A, .5f, 1.f, false, false,
            [&](const AudioStreamBus& block) {
                ++records;
                REQUIRE(block.route(AudioRoute::Mix).back() == .25f);
                REQUIRE(block.route(AudioRoute::A).back() == .5f);
            },
            [&](AudioStreamBus::Pcm block) { ++packets; REQUIRE(block.back() == .5f); },
            [&](AudioStreamBus::Pcm block) {
                ++writes;
                REQUIRE(block.back() == .25f);
                REQUIRE(block[block.size()-2] == 0.f);
            });
    }
    CHECK(records == 10);
    CHECK(packets == 10);
    CHECK(writes == 10);
    CHECK(port.droppedFrames() == 10240-256);
    audio::Packet p;
    REQUIRE(port.read(p));
    CHECK(p.signal.back().left == 0);
    CHECK(p.signal.back().right == .25f);
    port.subscribe({audio::Tap::Monitor, audio::Tap::Gain});
    bus.begin(false);
    auto* taps = bus.tapsFor(0);
    REQUIRE(taps);
    taps->samples = mix.size();
    taps->valid = true;
    bus.channel(0, vfo, false, false);
    bus.channel(1, vfo, false, false);
    auto ignore = [](auto&&) {};
    bus.publish(mix, AudioRoute::Mix, 1, 0, false, false, ignore, ignore, ignore);
    REQUIRE(port.read(p));
    CHECK(p.boundary == audio::Boundary::Unaligned);
    CHECK(p.frames == 0);
}

TEST_CASE("Live WFM taps work with muted monitor and no sound card, WAV and network remain independent", "[audio][engine]") {
    EngineTemp folder;
    auto stream = std::make_shared<audio::AudioStream>();
    auto feeds = std::make_shared<ReceiverBroadcast>();
    auto network = feeds->audio.subscribe();
    DemodParams p;
    p.mode = DemodMode::Wfm;
    p.offsetHz = 0;
    p.bandwidthHz = 150000;
    p.volume = 0;
    p.squelchEnabled = false;
    ReceiverEngine receiver(std::make_unique<DemoSource>(DemoMode::WfmTone,480000,true), {}, p, nullptr);
    receiver.setAudioAnalysis(stream);
    receiver.setBroadcast(feeds);
    audio::AnalysisWorker worker(stream);
    audio::Settings config;
    config.input = {audio::Tap::Gain, audio::Tap::Demodulated, 0};
    config.averages = 2;
    worker.start(config);
    REQUIRE(receiver.start(false));
    REQUIRE(receiver.startAudioRecording(folder.path("monitor.wav")));
    audio::FramePtr frame;
    REQUIRE(waitUntil([&]{
        frame = worker.take().latest;
        return frame && frame->end > 35000 && std::abs(frame->peakHz-700) < 1.;
    }));
    REQUIRE(frame->reference.size() == frame->spectrum.size());
    CHECK(frame->relativeDb < -.15);
    CHECK(frame->levels.left.rmsDb > -20);
    CHECK(frame->levels.right.rmsDb > -20);
    CHECK(std::abs(frame->levels.correlation) < .1);
    config.input = {audio::Tap::Monitor};
    worker.start(config);
    REQUIRE(waitUntil([&]{ frame = worker.take().latest; return bool(frame); }));
    CHECK(frame->levels.left.peakDb < -180.);
    worker.stop();
    CHECK_FALSE(stream->subscription());
    const auto before = receiver.stats().audioRecordingBytes;
    REQUIRE(waitUntil([&]{ return receiver.stats().audioRecordingBytes > before; }));
    std::uint64_t skipped = 0;
    const auto block = network->read(std::chrono::milliseconds(100), skipped);
    REQUIRE(block);
    CHECK(block->rate == 48000.);
    CHECK(std::any_of(block->pairs.begin(),block->pairs.end(),[](float v){return std::abs(v)>.1f;}));
    receiver.stop();
    REQUIRE(std::filesystem::file_size(folder.path("monitor.wav")) > 10000);
}

TEST_CASE("A long tap take stays on its VFO across display changes and closes at a filter edit", "[tap-capture]") {
    using namespace audio;
    EngineTemp folder;
    TapRecorder take;
    AudioStream display;
    AudioStreamBus bus(&display,take.stream().get());
    const auto path = folder.path("fixed-vfo.wav");
    REQUIRE(take.start(path,false,{Tap::Filtered,Tap::Off,1}));
    display.subscribe({Tap::Gain,Tap::Demodulated,0});
    constexpr unsigned frames = 960;
    std::array<float,2*frames> mix{};
    const auto ignore = [](auto&&) {};
    for (unsigned block=0; block<=2300; ++block) {
        if (block==760) display.subscribe({Tap::Gain,Tap::Filtered,1});
        if (block==1530) display.unsubscribe();
        bus.begin(false);
        for (int id=0; id<2; ++id) {
            if (auto* t=bus.tapsFor(id)) {
                t->samples=mix.size();
                t->valid=true;
                std::fill(t->demodulated.begin(),t->demodulated.end(),-.25f);
                std::fill(t->gain.begin(),t->gain.end(),.125f);
                std::fill(t->filtered.begin(),t->filtered.end(),id ? .5f : 0.f);
            }
            bus.channel(id,mix,false,false,block==2300 && id==1);
        }
        bus.publish(mix,AudioRoute::Mix,1,0,false,false,ignore,ignore,ignore);
        Packet p;
        if (block < 1530) {
            if (block==0 || block==760) {
                REQUIRE(display.read(p));
                CHECK(p.signal.front().left==.125f);
                CHECK(p.reference.front().right==(block==0 ? -.25f : .5f));
            }
            while (display.read(p)) {}
        }
        // Simulate 46 seconds of sample time, bounded by the disk worker.
        if ((block+1)%48==0)
            REQUIRE(waitUntil([&]{return take.frames()>=(block+1)*frames;}));
    }
    REQUIRE(waitUntil([&]{return take.state()==TapRecorder::State::Done;}));
    const auto result=take.take();
    REQUIRE(result.error.empty());
    CHECK(result.endedBy==Boundary::Route);
    CHECK(take.frames()==46*48000);
    const auto size=std::filesystem::file_size(path);
    CHECK(size==96+4*take.frames());
    std::ifstream input(path,std::ios::binary);
    input.seekg(96);
    std::array<std::int16_t,960> data{};
    bool correct=true;
    while (input.read(reinterpret_cast<char*>(data.data()),sizeof(data)))
        correct &= std::all_of(data.begin(),data.end(),[](auto v){return v==16384;});
    CHECK(correct);
    CHECK(input.eof());
    input.close();
    REQUIRE(take.start(path,false,{Tap::Monitor}));
    REQUIRE(waitUntil([&]{return take.state()==TapRecorder::State::Done;}));
    CHECK_FALSE(take.take().error.empty());
    CHECK(std::filesystem::file_size(path)==size);
}

TEST_CASE("A destination created during FLAC recording leaves both files intact", "[audio-finalize]") {
    EngineTemp folder;
    TapRecorder take;
    const auto path = folder.path("collision.flac");
    const auto recovery = folder.path("collision.flac.partial.wav");
    REQUIRE(take.start(path,true,{audio::Tap::Filtered}));
    auto port = take.stream();
    const auto input = port->subscription();
    constexpr unsigned frames = 13111;
    std::vector<float> pcm(2*frames,.25f);
    port->publish(input,pcm);
    REQUIRE(waitUntil([&]{return take.frames()==frames;}));
    // A file dialog or another application takes the name after writing began.
    std::ofstream(path,std::ios::binary) << "occupied";
    take.stop();
    REQUIRE(waitUntil([&]{return take.state()==TapRecorder::State::Done;},std::chrono::seconds(15)));
    const auto result = take.take();
    CHECK_FALSE(result.error.empty());
    CHECK(result.file==recovery);
    REQUIRE(std::filesystem::file_size(recovery)==96+4*frames);
    std::ifstream original(path,std::ios::binary);
    CHECK(std::string(std::istreambuf_iterator<char>(original),{})=="occupied");
    CHECK(std::distance(std::filesystem::directory_iterator(folder.directory),std::filesystem::directory_iterator())==2);
}

#ifdef _WIN32
TEST_CASE("A fractional second clip keeps its exact duration at 44.1 kHz in FLAC", "[.windows-flac][audio-finalize]") {
    std::vector<audio::Stereo> pcm(24013);
    for (std::size_t i=0; i<pcm.size(); ++i) {
        const auto v = float(.25*std::sin(kTwoPi*880*i/48000.));
        pcm[i] = {v,-v};
    }
    const auto bytes=encodeAudioClip(pcm,44100,true);
    REQUIRE(bytes.size()>42);
    std::uint64_t info = 0;
    for (int i=18;i<26;++i) info=(info<<8)|bytes[i];
    CHECK((info>>44)==44100);
    CHECK((info&0xfffffffffull)==22062);
}
#endif
