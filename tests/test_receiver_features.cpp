#include "core/ReceiverEngine.h"

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <random>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

using namespace sdrx;

namespace {
constexpr double sourceRate = 240000.0;

struct RecordingFiles {
    std::filesystem::path directory = std::filesystem::temp_directory_path()
        / ("sdrx-vfo-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    RecordingFiles() { std::filesystem::create_directory(directory); }
    ~RecordingFiles() { std::error_code error; std::filesystem::remove_all(directory, error); }
    std::filesystem::path path(const char* name) const { return directory / name; }
};

class FiniteIqSource final : public ISampleSource {
public:
    explicit FiniteIqSource(std::vector<cf32> iq) : iq_(std::move(iq)) {
        info_.name = "Synthetic receiver feature fixture";
        info_.type = "test";
        info_.sampleRate = sourceRate;
    }
    const SourceInfo& info() const override { return info_; }
    std::ptrdiff_t read(cf32* output, std::size_t count) override {
        const auto position = position_.load();
        count = std::min(count, iq_.size() - position);
        std::copy_n(iq_.data() + position, count, output);
        position_.store(position + count);
        return static_cast<std::ptrdiff_t>(count);
    }
    bool endOfStream() const override { return position_.load() == iq_.size(); }
private:
    SourceInfo info_;
    std::vector<cf32> iq_;
    std::atomic<std::size_t> position_{0};
};

std::vector<cf32> twoAmStations() {
    // 180000 samples fit entirely in the engine's input ring. Neither a slow CI
    // machine nor the audio device can cause fixture samples to be discarded.
    std::vector<cf32> iq(180000);
    for (std::size_t i = 0; i < iq.size(); ++i) {
        const double t = static_cast<double>(i) / sourceRate;
        const double a = 0.25 * (1.0 + 0.5 * std::sin(kTwoPi * 900.0 * t));
        const double b = 0.25 * (1.0 + 0.5 * std::sin(kTwoPi * 2100.0 * t));
        iq[i] = cf32(static_cast<float>(a * std::cos(kTwoPi * -35000.0 * t)
                                      + b * std::cos(kTwoPi * 45000.0 * t)),
                     static_cast<float>(a * std::sin(kTwoPi * -35000.0 * t)
                                      + b * std::sin(kTwoPi * 45000.0 * t)));
    }
    return iq;
}

std::vector<cf32> stereoFmStation() {
    std::vector<cf32> iq(216000); // 0.9 seconds, also below input-ring capacity.
    double phase = 0.0;
    for (std::size_t i = 0; i < iq.size(); ++i) {
        const double t = static_cast<double>(i) / sourceRate;
        const double left = 0.25 * std::sin(kTwoPi * 1000.0 * t);
        const double right = 0.25 * std::sin(kTwoPi * 2000.0 * t);
        const double pilotPhase = kTwoPi * 19000.0 * t + 0.37;
        const double multiplex = 0.5 * (left + right)
            + 0.5 * (left - right) * std::sin(2.0 * pilotPhase)
            + 0.1 * std::sin(pilotPhase);
        phase = std::remainder(phase + kTwoPi * 75000.0 * multiplex / sourceRate, kTwoPi);
        iq[i] = 0.4f * cf32(static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase)));
    }
    return iq;
}

std::uint32_t little32(const unsigned char* bytes) {
    return std::uint32_t(bytes[0]) | (std::uint32_t(bytes[1]) << 8)
        | (std::uint32_t(bytes[2]) << 16) | (std::uint32_t(bytes[3]) << 24);
}

struct AudioRecording {
    unsigned channels = 0;
    unsigned sampleRate = 0;
    std::vector<float> samples;
};

AudioRecording readAudio(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    unsigned char header[12]{};
    input.read(reinterpret_cast<char*>(header), sizeof(header));
    REQUIRE(std::memcmp(header, "RIFF", 4) == 0);
    REQUIRE(std::memcmp(header + 8, "WAVE", 4) == 0);
    AudioRecording result;
    for (;;) {
        unsigned char chunk[8]{};
        input.read(reinterpret_cast<char*>(chunk), sizeof(chunk));
        REQUIRE(input.good());
        const auto size = little32(chunk + 4);
        if (std::memcmp(chunk, "fmt ", 4) == 0) {
            REQUIRE(size >= 16);
            unsigned char format[16]{};
            input.read(reinterpret_cast<char*>(format), sizeof(format));
            REQUIRE(format[0] == 3); // IEEE float, no lossy audio conversion.
            REQUIRE(format[1] == 0);
            REQUIRE(format[14] == 32);
            result.channels = unsigned(format[2]) | (unsigned(format[3]) << 8);
            result.sampleRate = little32(format + 4);
            input.seekg(size - sizeof(format) + (size & 1u), std::ios::cur);
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            REQUIRE(size % sizeof(float) == 0);
            result.samples.resize(size / sizeof(float));
            input.read(reinterpret_cast<char*>(result.samples.data()), size);
            REQUIRE(input.good());
            return result;
        } else {
            input.seekg(size + (size & 1u), std::ios::cur);
        }
    }
}

double toneAmplitude(const AudioRecording& audio, unsigned channel, double frequency) {
    const auto frames = audio.samples.size() / audio.channels;
    const auto count = std::min<std::size_t>(12000, frames);
    if (count < 2 || channel >= audio.channels) return 0.0;
    double real = 0.0, imaginary = 0.0, windowSum = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        const double window = 0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(i) / (count - 1));
        const double value = audio.samples[(frames - count + i) * audio.channels + channel] * window;
        const double phase = kTwoPi * frequency * static_cast<double>(i) / audio.sampleRate;
        real += value * std::cos(phase);
        imaginary -= value * std::sin(phase);
        windowSum += window;
    }
    return 2.0 * std::hypot(real, imaginary) / windowSum;
}

EngineStats receiveToFile(ReceiverEngine& engine, const std::filesystem::path& path, AudioRoute route = AudioRoute::Mix) {
    REQUIRE(engine.startAudioRecording(path, route));
    REQUIRE(engine.start(false));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (engine.running() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const bool completed = !engine.running();
    engine.stop();
    REQUIRE(completed);
    const auto stats = engine.stats();
    INFO(stats.error);
    REQUIRE(stats.error.empty());
    REQUIRE(stats.recordingError.empty());
    REQUIRE(stats.samplesDropped == 0);
    return stats;
}

DemodParams amChannel(double offset) {
    DemodParams result;
    result.mode = DemodMode::Am;
    result.offsetHz = offset;
    result.bandwidthHz = 8000.0;
    result.squelchDb = -140.0;
    result.deemphasis = false;
    return result;
}
} // namespace

TEST_CASE("Secondary VFO validates its complete passband without changing the primary", "[engine][vfo]") {
    const auto primary = amChannel(-35000.0);
    ReceiverEngine engine(std::make_unique<FiniteIqSource>(twoAmStations()), {}, primary, nullptr);
    REQUIRE_FALSE(engine.secondaryEnabled());
    auto secondary = amChannel(45000.0);
    REQUIRE(engine.setSecondaryDemodParams(secondary));
    REQUIRE(engine.demodParams().offsetHz == primary.offsetHz);
    REQUIRE(engine.secondaryDemodParams().offsetHz == secondary.offsetHz);

    SECTION("AM bandwidth crosses the sampled edge") { secondary.offsetHz = 119000.0; }
    SECTION("USB extends upward from its carrier") {
        secondary.mode = DemodMode::Usb; secondary.offsetHz = 115000.0;
    }
    SECTION("LSB extends downward from its carrier") {
        secondary.mode = DemodMode::Lsb; secondary.offsetHz = -115000.0;
    }
    SECTION("Nonfinite offset") { secondary.offsetHz = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("Nonfinite bandwidth") { secondary.bandwidthHz = std::numeric_limits<double>::infinity(); }
    REQUIRE_FALSE(engine.setSecondaryDemodParams(secondary));
    REQUIRE(engine.secondaryDemodParams().offsetHz == 45000.0);
    REQUIRE(engine.secondaryDemodParams().mode == DemodMode::Am);
    REQUIRE(engine.demodParams().offsetHz == primary.offsetHz);
    REQUIRE_FALSE(engine.lastError().empty());
}

TEST_CASE("Secondary VFO demodulates a second station and its volume changes the recorded mix", "[engine][vfo][recording]") {
    RecordingFiles files;
    const auto primary = amChannel(-35000.0);
    auto secondary = amChannel(45000.0);
    double aOnly = 0.0, aMixed = 0.0, bMixed = 0.0, bQuiet = 0.0;
    for (unsigned run = 0; run < 4; ++run) {
        CAPTURE(run);
        ReceiverEngine engine(std::make_unique<FiniteIqSource>(twoAmStations()), {}, primary, nullptr);
        secondary.volume = run == 2 ? 0.25 : (run == 3 ? 0.0 : 1.0);
        REQUIRE(engine.setSecondaryDemodParams(secondary));
        engine.setSecondaryEnabled(run != 0);
        const char* names[] = {"primary.wav", "both.wav", "quiet-secondary.wav", "muted-secondary.wav"};
        const auto path = files.path(names[run]);
        const auto stats = receiveToFile(engine, path);
        REQUIRE(stats.samplesRead == 180000);
        REQUIRE(stats.secondaryEnabled == (run != 0));
        if (run != 0) {
            REQUIRE(stats.secondaryPowerDb > -30.0);
            REQUIRE(stats.secondarySquelchOpen);
        }
        const auto audio = readAudio(path);
        REQUIRE(audio.channels == 2);
        REQUIRE(audio.sampleRate == 48000);
        REQUIRE(audio.samples.size() > 60000);
        REQUIRE(audio.samples.size() % 2 == 0);
        const double a = toneAmplitude(audio, 0, 900.0);
        const double b = toneAmplitude(audio, 0, 2100.0);
        CAPTURE(a, b);
        REQUIRE(a > 0.04);
        REQUIRE(toneAmplitude(audio, 1, 900.0) == Catch::Approx(a).margin(0.00001));
        REQUIRE(toneAmplitude(audio, 1, 2100.0) == Catch::Approx(b).margin(0.00001));
        if (run == 0) { aOnly = a; REQUIRE(b < a * 0.01); }
        if (run == 1) { aMixed = a; bMixed = b; REQUIRE(b > 0.04); }
        if (run == 2) { bQuiet = b; REQUIRE(b > 0.01); }
        if (run == 3) { REQUIRE(b < a * 0.01); REQUIRE(a == Catch::Approx(aOnly).epsilon(0.03)); }
    }
    REQUIRE(aMixed < aOnly * 0.6);
    REQUIRE(aMixed > aOnly * 0.4);
    REQUIRE(bQuiet < bMixed * 0.5);
    REQUIRE(bQuiet > bMixed * 0.3);
}

TEST_CASE("Audio recordings route each VFO before plugins and process the mix", "[engine][vfo][recording]") {
    RecordingFiles files;
    PluginManager plugins;
    REQUIRE(plugins.scan(std::filesystem::path(SDRX_DEMO_PLUGIN).parent_path()) >= 1);
    const auto run = [&](AudioRoute route, bool usePlugins, const char* filename) {
        auto primary = amChannel(-35000.0);
        primary.volume = 0.0; // Monitoring mute cannot mute recording.
        ReceiverEngine engine(std::make_unique<FiniteIqSource>(twoAmStations()), {}, primary, &plugins);
        REQUIRE_FALSE(engine.startAudioRecording(files.path("disabled.wav"), AudioRoute::B));
        REQUIRE(engine.setSecondaryDemodParams(amChannel(45000.0)));
        engine.setSecondaryEnabled(true);
        engine.setMonitorRoute(AudioRoute::B);
        engine.setPluginsEnabled(usePlugins);
        receiveToFile(engine, files.path(filename), route);
        auto audio = readAudio(files.path(filename));
        REQUIRE(std::all_of(audio.samples.begin(), audio.samples.end(), [](float sample) {
            return std::isfinite(sample) && std::abs(sample) <= 1.0f;
        }));
        return audio;
    };
    const auto a = run(AudioRoute::A, true, "a.wav");
    REQUIRE(toneAmplitude(a, 0, 900) > 0.05);
    REQUIRE(toneAmplitude(a, 0, 2100) < 0.001);
    REQUIRE(a.samples == run(AudioRoute::A, false, "a-no-plugin.wav").samples);
    const auto b = run(AudioRoute::B, true, "b.wav");
    REQUIRE(toneAmplitude(b, 0, 2100) > 0.05);
    REQUIRE(toneAmplitude(b, 0, 900) < 0.001);
    REQUIRE(b.samples == run(AudioRoute::B, false, "b-no-plugin.wav").samples);
    const auto mix = run(AudioRoute::Mix, true, "mix.wav");
    REQUIRE(toneAmplitude(mix, 0, 900) > 0.02);
    REQUIRE(toneAmplitude(mix, 0, 2100) > 0.02);
    REQUIRE(mix.samples != run(AudioRoute::Mix, false, "mix-no-plugin.wav").samples);
}

TEST_CASE("Single VFO recordings clip overrange RAW samples and replace NaN", "[engine][vfo][recording]") {
    RecordingFiles files;
    for (const AudioRoute route : {AudioRoute::A, AudioRoute::B}) {
        std::vector<cf32> samples(180000, {2.0f, -2.0f});
        samples[90000] = {std::numeric_limits<float>::quiet_NaN(), 0.0f};
        DemodParams params;
        params.mode = DemodMode::Raw;
        params.offsetHz = 0;
        params.bandwidthHz = 12000;
        params.squelchEnabled = false;
        ReceiverEngine engine(std::make_unique<FiniteIqSource>(std::move(samples)), {}, params, nullptr);
        REQUIRE(engine.setSecondaryDemodParams(params));
        engine.setSecondaryEnabled(true);
        const auto path = files.path(route == AudioRoute::A ? "clip-a.wav" : "clip-b.wav");
        receiveToFile(engine, path, route);
        const auto audio = readAudio(path);
        REQUIRE(std::all_of(audio.samples.begin(), audio.samples.end(), [](float sample) {
            return std::isfinite(sample) && std::abs(sample) <= 1.0f;
        }));
        REQUIRE(std::count(audio.samples.begin(), audio.samples.end(), 1.0f) > 1000);
        REQUIRE(std::count(audio.samples.begin(), audio.samples.end(), -1.0f) > 1000);
    }
}

TEST_CASE("WFM stereo reaches the recorded left and right channels", "[engine][stereo][recording]") {
    RecordingFiles files;
    DemodParams params;
    params.mode = DemodMode::Wfm;
    params.offsetHz = 0.0;
    params.bandwidthHz = 200000.0;
    params.squelchDb = -140.0;
    params.deemphasis = false;
    params.wfmStereo = true;
    params.volume = 0.0; // Recording must remain independent of monitor mute.
    ReceiverEngine engine(std::make_unique<FiniteIqSource>(stereoFmStation()), {}, params, nullptr);
    const auto path = files.path("stereo.wav");
    const auto stats = receiveToFile(engine, path);
    REQUIRE(stats.samplesRead == 216000);
    REQUIRE(stats.stereoLocked);
    REQUIRE(stats.stereoBlend > 0.9);
    const auto audio = readAudio(path);
    REQUIRE(audio.channels == 2);
    REQUIRE(audio.sampleRate == 48000);
    REQUIRE(audio.samples.size() > 80000);
    const double left = toneAmplitude(audio, 0, 1000.0);
    const double right = toneAmplitude(audio, 1, 2000.0);
    REQUIRE(left > 0.15);
    REQUIRE(right > 0.15);
    REQUIRE(toneAmplitude(audio, 0, 2000.0) < left * 0.1);
    REQUIRE(toneAmplitude(audio, 1, 1000.0) < right * 0.1);
    REQUIRE(std::all_of(audio.samples.begin(), audio.samples.end(), [](float value) {
        return std::isfinite(value) && std::abs(value) <= 1.0f;
    }));
}

TEST_CASE("VFOs with different channel rates preserve the complete audio timeline", "[engine][vfo][recording]") {
    RecordingFiles files;
    const auto primary = amChannel(-35000.0); // 8 kHz passband, 48 kSa/s channel.
    auto secondary = amChannel(45000.0);
    secondary.bandwidthHz = 48000.0; // 120 kSa/s channel, different output sizes per IQ block.
    secondary.volume = 1.0;
    ReceiverEngine engine(std::make_unique<FiniteIqSource>(twoAmStations()), {}, primary, nullptr);
    REQUIRE(engine.setSecondaryDemodParams(secondary));
    engine.setSecondaryEnabled(true);
    const auto path = files.path("different-rates.wav");
    const auto stats = receiveToFile(engine, path);
    REQUIRE(stats.samplesRead == 180000);
    const auto audio = readAudio(path);
    REQUIRE(audio.channels == 2);
    REQUIRE(audio.sampleRate == 48000);
    REQUIRE(audio.samples.size() % 2 == 0);
    const auto frames = audio.samples.size() / 2;
    CAPTURE(frames);
    // 0.75 seconds at 48 kSa/s. A per-block min(A,B) mixer steadily loses
    // samples here; retaining unmatched frames permits only terminal rounding.
    REQUIRE(frames >= 35997);
    REQUIRE(frames <= 36003);
    REQUIRE(toneAmplitude(audio, 0, 900.0) > 0.04);
    REQUIRE(toneAmplitude(audio, 0, 2100.0) > 0.04);
}

TEST_CASE("Spectrum inversion reaches FFT audio and recorded IQ consistently", "[engine][iq-correction][recording]") {
    RecordingFiles files;
    std::vector<cf32> samples(180000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double t = static_cast<double>(i) / sourceRate;
        const double amplitude = 0.25 * (1.0 + 0.5 * std::sin(kTwoPi * 900.0 * t));
        samples[i] = static_cast<float>(amplitude) * cf32(static_cast<float>(std::cos(kTwoPi * 35000.0 * t)),
                                                        static_cast<float>(std::sin(kTwoPi * 35000.0 * t)));
    }
    ReceiverEngine engine(std::make_unique<FiniteIqSource>(samples), {}, amChannel(-35000.0), nullptr);
    REQUIRE(engine.setInputCorrection(false, true));
    std::atomic<double> peakFrequency{0.0};
    engine.setFrameCallback([&](const auto& frame) {
        peakFrequency.store((static_cast<double>(frame->peakBin) / frame->fftSize - 0.5) * frame->sampleRate);
    });
    const auto iqPath = files.path("inverted-iq.wav");
    REQUIRE(engine.startIqRecording(iqPath));
    REQUIRE(engine.setInputCorrection(false, true)); // An unchanged request is harmless.
    REQUIRE_FALSE(engine.setInputCorrection(true, true));
    REQUIRE_FALSE(engine.setInputCorrection(false, false));
    REQUIRE_FALSE(engine.setFrequencyShift(1000.0));
    REQUIRE_FALSE(engine.setDeviceOption("direct_samp", "1"));
    const auto audioPath = files.path("inverted-audio.wav");
    const auto stats = receiveToFile(engine, audioPath);
    REQUIRE(stats.samplesRead == samples.size());
    REQUIRE(peakFrequency.load() == Catch::Approx(-35000.0).margin(60.0));
    REQUIRE(toneAmplitude(readAudio(audioPath), 0, 900.0) > 0.1);
    WavIqSource recorded(iqPath, false, false);
    INFO(recorded.error());
    REQUIRE(recorded.isOpen());
    std::vector<cf32> reloaded(samples.size());
    REQUIRE(recorded.read(reloaded.data(), reloaded.size()) == static_cast<std::ptrdiff_t>(samples.size()));
    REQUIRE(std::equal(samples.begin(), samples.end(), reloaded.begin(),
                       [](cf32 original, cf32 actual) { return actual == std::conj(original); }));
}

TEST_CASE("RAW receiver preserves independent IQ channels when audio plugins are enabled", "[engine][raw][plugin]") {
    RecordingFiles files;
    PluginManager plugins;
    REQUIRE(plugins.scan(std::filesystem::path(SDRX_DEMO_PLUGIN).parent_path()) >= 1);
    std::vector<cf32> samples(180000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double t = static_cast<double>(i) / sourceRate;
        samples[i] = {static_cast<float>(0.05 * std::cos(kTwoPi * 1000.0 * t)),
                      static_cast<float>(0.03 * std::sin(kTwoPi * 2000.0 * t))};
    }
    DemodParams params;
    params.mode = DemodMode::Raw;
    params.offsetHz = 0.0; params.bandwidthHz = 12000.0; params.squelchDb = -140.0;
    std::vector<float> reference;
    for (int run = 0; run < 2; ++run) {
        ReceiverEngine engine(std::make_unique<FiniteIqSource>(samples), {}, params, &plugins);
        engine.setPluginsEnabled(run == 1);
        const auto path = files.path(run == 0 ? "raw.wav" : "raw-with-plugin.wav");
        receiveToFile(engine, path);
        const auto recorded = readAudio(path);
        REQUIRE(toneAmplitude(recorded, 0, 1000.0) > 0.04);
        REQUIRE(toneAmplitude(recorded, 1, 2000.0) > 0.02);
        REQUIRE(toneAmplitude(recorded, 0, 2000.0) < 0.001);
        REQUIRE(toneAmplitude(recorded, 1, 1000.0) < 0.001);
        if (run == 0) reference = recorded.samples;
        else REQUIRE(recorded.samples == reference);
    }
}

TEST_CASE("Three simultaneous channels keep C audio separate from both A and B", "[engine][vfo][extension]") {
    RecordingFiles files;
    for (bool mix : {false, true}) {
        auto iq = twoAmStations();
        for (std::size_t i = 0; i < iq.size(); ++i) {
            const double t = double(i) / sourceRate;
            iq[i] += std::polar(float(0.2 + 0.12 * std::sin(kTwoPi * 1500 * t)), float(kTwoPi * 80000 * t));
        }
        ReceiverEngine engine(std::make_unique<FiniteIqSource>(std::move(iq)), {}, amChannel(-35000), nullptr);
        REQUIRE(engine.setChannelParams(1, amChannel(45000))); engine.enableChannel(1, true);
        REQUIRE(engine.setChannelParams(2, amChannel(80000), -1.0)); engine.enableChannel(2, true);
        const auto path = files.path(mix ? "mix.wav" : "c.wav");
        receiveToFile(engine, path, mix ? AudioRoute::Mix : vfoRoute(2));
        const auto out = readAudio(path);
        REQUIRE(toneAmplitude(out, 0, 1500) > 0.018);
        if (mix) {
            REQUIRE(toneAmplitude(out, 1, 1500) < 0.001);
            REQUIRE(toneAmplitude(out, 1, 900) > 0.01);
            REQUIRE(toneAmplitude(out, 1, 2100) > 0.01);
        } else {
            REQUIRE(toneAmplitude(out, 0, 900) < 0.001);
            REQUIRE(toneAmplitude(out, 0, 2100) < 0.001);
        }
    }
}

TEST_CASE("SNR squelch measures its own pre-IF with the display closed", "[dsp][squelch][extension]") {
    auto p = amChannel(0);
    p.snrSquelch = true; p.snrThresholdDb = 12;
    Demodulator demod(48000, p);
    std::mt19937 rng(48); std::normal_distribution<float> noise(0, 0.03f);
    std::vector<cf32> input(256); std::vector<float> audio;
    auto feed = [&](float gain, float carrier) {
        for (int block = 0; block < 110; ++block) {
            for (auto& iq : input) iq = gain * cf32(carrier + noise(rng), noise(rng));
            demod.processStereo(input.data(), input.size(), audio);
        }
        return demod.squelchOpen();
    };
    REQUIRE_FALSE(feed(1, 0));
    REQUIRE(feed(1, .3f));
    REQUIRE(feed(.001f, .3f)); // Same SNR at 60 dB less absolute level.
    REQUIRE_FALSE(feed(4, 0));
    p.offsetHz = 9000; demod.setParams(p);
    demod.processStereo(input.data(), 32, audio);
    REQUIRE_FALSE(demod.squelchOpen());
    REQUIRE_FALSE(std::isfinite(demod.squelchSnrDb()));
}

TEST_CASE("Armed audio recording saves each squelch burst and no idle WAV", "[engine][recording][extension]") {
    RecordingFiles files;
    auto p = amChannel(0); p.squelchDb = -30;
    const bool hasSignal = GENERATE(false, true);
    std::vector<cf32> samples(240000);
    if (hasSignal) for (int i = 0; i < int(samples.size()); ++i) {
        const double t = i / sourceRate;
        if ((t >= .09 && t < .15) || (t >= .65 && t < .72)) samples[i] = {float(.25 + .12 * std::sin(kTwoPi * 700*t)), 0};
    }
    ReceiverEngine engine(std::make_unique<FiniteIqSource>(std::move(samples)), {}, p, nullptr);
    REQUIRE(engine.startAudioRecording(files.path("gated.wav"), AudioRoute::A, 1, WavEncoding::Float32, true));
    REQUIRE(std::filesystem::is_empty(files.directory));
    REQUIRE(engine.start(false));
    for (int i = 0; i < 2500 && engine.running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    REQUIRE_FALSE(engine.running()); engine.stop();
    REQUIRE(engine.stats().recordingError.empty());
    unsigned bursts = 0;
    for (auto& entry : std::filesystem::directory_iterator(files.directory)) if (entry.path().extension() == ".wav") {
        ++bursts; const auto out = readAudio(entry.path());
        REQUIRE(out.samples.size() > 2500); REQUIRE(out.samples.size() < 14000);
        REQUIRE(std::any_of(out.samples.begin(), out.samples.begin()+2000, [](float x) { return std::abs(x) > .01f; }));
        REQUIRE(std::filesystem::exists(entry.path().string() + ".json"));
    }
    REQUIRE(bursts == (hasSignal ? 2u : 0u));
}
