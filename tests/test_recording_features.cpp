#include "core/SampleSource.h"
#include "core/WavRecorder.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

using namespace sdrx;

namespace {
struct RecordingFiles {
    std::filesystem::path directory = std::filesystem::temp_directory_path()
        / ("sdrx-recording-features-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    RecordingFiles() { std::filesystem::create_directory(directory); }
    ~RecordingFiles() { std::error_code error; std::filesystem::remove_all(directory, error); }
    std::filesystem::path path(const char* name) const { return directory / name; }
};
std::string readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
std::uint64_t little(const std::string& bytes, std::size_t offset, unsigned length) {
    std::uint64_t result = 0;
    for (unsigned i = 0; i < length; ++i)
        result |= std::uint64_t(static_cast<unsigned char>(bytes.at(offset + i))) << (8 * i);
    return result;
}
void expectJsonNumber(const std::string& json, const char* key, std::uint64_t value) {
    const auto expected = '"' + std::string(key) + "\": " + std::to_string(value) + ',';
    REQUIRE(json.find(expected) != std::string::npos);
}
}

TEST_CASE("IQ segment rotation preserves all frames across block and file boundaries", "[recording][segmentation]") {
    RecordingFiles files;
    RecordingOptions options;
    options.segmentBytes = 35; // Four whole 8-byte IQ frames, not 35 arbitrary bytes.
    options.frequencyCorrectionPpm = -2.5;
    options.iqProcessing = {true, true};
    options.sourceName = "Receiver \"A\"\nUSB";
    options.tunedFrequencyHz = 433925000;
    options.demodulation = "NFM";
    std::vector<cf32> input(13);
    for (std::size_t i = 0; i < input.size(); ++i) input[i] = {float(i) / 16, -float(i) / 32};
    WavRecorder writer;
    REQUIRE(writer.start(files.path("capture.wav"), 240000, 2, 433920000, options));
    REQUIRE(writer.push(input.data(), 3));
    writer.annotate("tuned_frequency_hz", "433930000");
    REQUIRE(writer.push(input.data() + 3, 7));
    writer.annotate("demodulation", "AM");
    REQUIRE(writer.push(input.data() + 10, 3));
    writer.stop();
    REQUIRE(writer.lastError().empty());
    REQUIRE(writer.bytesWritten() == input.size() * sizeof(cf32));
    REQUIRE_FALSE(std::filesystem::exists(files.path("capture.part005.wav")));

    const char* names[] = {"capture.wav", "capture.part002.wav", "capture.part003.wav", "capture.part004.wav"};
    std::vector<cf32> concatenated;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto count = i == 3 ? 1u : 4u;
        WavIqSource source(files.path(names[i]), false, false);
        REQUIRE(source.isOpen());
        REQUIRE(source.info().centerFrequency == Catch::Approx(433920000));
        REQUIRE(source.info().recordedIqProcessing.has_value());
        REQUIRE(source.info().recordedIqProcessing->correction);
        REQUIRE(source.info().recordedIqProcessing->invertSpectrum);
        REQUIRE(source.durationSeconds() == Catch::Approx(double(count) / 240000));
        std::vector<cf32> samples(count + 1);
        REQUIRE(source.read(samples.data(), samples.size()) == count);
        concatenated.insert(concatenated.end(), samples.begin(), samples.begin() + count);
        auto metadataPath = files.path(names[i]); metadataPath += ".json";
        const auto json = readFile(metadataPath);
        REQUIRE(json.find("\"datatype\": \"float32_le\"") != std::string::npos);
        expectJsonNumber(json, "sample_start", i * 4);
        expectJsonNumber(json, "sample_count", count);
        REQUIRE(json.find("\"complete\": true") != std::string::npos);
        REQUIRE(json.find("\"initial_parameters_scope\": \"session-start\"") != std::string::npos);
        REQUIRE(json.find("\"frequency_correction_ppm\": -2.5") != std::string::npos);
        REQUIRE(json.find("\"iq_correction\": true,") != std::string::npos);
        REQUIRE(json.find("\"invert_spectrum\": true,") != std::string::npos);
        REQUIRE(json.find("Receiver \\\"A\\\"\\u000aUSB") != std::string::npos);
        if (i == 0) {
            REQUIRE(json.find("\"sample_start\": 3, \"event\": \"tuned_frequency_hz\"") != std::string::npos);
        }
        if (i == 2) {
            REQUIRE(json.find("\"sample_start\": 10, \"event\": \"demodulation\"") != std::string::npos);
        }
        if (i >= 1) REQUIRE(json.find("\"tuned_frequency_hz\": \"433930000\"") != std::string::npos);
        if (i == 3) REQUIRE(json.find("\"demodulation\": \"AM\"") != std::string::npos);
    }
    REQUIRE(concatenated == input);
}

TEST_CASE("Stereo audio metadata cannot be mistaken for RF IQ", "[recording][stereo]") {
    RecordingFiles files;
    WavRecorder writer;
    const float audio[] = {0.25f, -0.25f, 0.5f, -0.5f};
    REQUIRE(writer.start(files.path("audio.wav"), 48000, 2));
    REQUIRE(writer.push(audio, 4));
    writer.stop();
    REQUIRE(writer.lastError().empty());
    const auto wav = readFile(files.path("audio.wav"));
    REQUIRE(wav.size() == 108 + sizeof(audio));
    REQUIRE(wav.substr(84, 4) == "sdrt");
    REQUIRE(little(wav, 92, 4) == 1);
    REQUIRE(little(wav, 96, 4) == 1);
    REQUIRE(wav.substr(100, 4) == "data");
    REQUIRE(little(wav, 58, 2) == 2);
    REQUIRE(wav.find("sdrx") == std::string::npos);
    const auto json = readFile(files.path("audio.wav.json"));
    REQUIRE(json.find("\"signal_type\": \"audio\"") != std::string::npos);
    REQUIRE(json.find("\"iq_correction\"") == std::string::npos);
    REQUIRE(json.find("\"invert_spectrum\"") == std::string::npos);
    REQUIRE(json.find("\"center_frequency_hz\": null") != std::string::npos);
    expectJsonNumber(json, "sample_count", 2);
    {
        WavIqSource source(files.path("audio.wav"), false, false);
        REQUIRE_FALSE(source.isOpen());
        REQUIRE(source.error().find("音频 WAV") != std::string::npos);
    }
    // Moving a recording without its sidecar must not lose its media type.
    REQUIRE(std::filesystem::remove(files.path("audio.wav.json")));
    WavIqSource moved(files.path("audio.wav"), false, false);
    REQUIRE_FALSE(moved.isOpen());
    REQUIRE(moved.error().find("音频 WAV") != std::string::npos);
}

TEST_CASE("Rotation refuses to overwrite existing files and preserves the preceding segment", "[recording][segmentation]") {
    RecordingFiles files;
    { std::ofstream existing(files.path("capture.part002.wav"), std::ios::binary); existing << "keep this existing recording"; }
    RecordingOptions options; options.segmentBytes = 16;
    WavRecorder writer;
    const cf32 input[] = {{0.1f, 0.2f}, {0.3f, 0.4f}, {0.5f, 0.6f}};
    REQUIRE(writer.start(files.path("capture.wav"), 240000, 2, 100000000, options));
    REQUIRE(writer.push(input, 3));
    writer.stop();
    REQUIRE_FALSE(writer.lastError().empty());
    REQUIRE(writer.bytesWritten() == 16);
    REQUIRE(readFile(files.path("capture.part002.wav")) == "keep this existing recording");
    WavIqSource source(files.path("capture.wav"), false, false);
    REQUIRE(source.isOpen());
    cf32 output[3];
    REQUIRE(source.read(output, 3) == 2);
    REQUIRE(output[0] == input[0]);
    REQUIRE(output[1] == input[1]);
    REQUIRE_FALSE(std::filesystem::exists(files.path("capture.part003.wav")));

    // Reusing a writer must reset its counters, rotation number and error state.
    REQUIRE(writer.start(files.path("second.wav"), 240000, 2, 100000000, options));
    REQUIRE(writer.push(input, 3));
    writer.stop();
    REQUIRE(writer.lastError().empty());
    REQUIRE(writer.bytesWritten() == sizeof(input));
    REQUIRE(std::filesystem::exists(files.path("second.part002.wav")));
}

TEST_CASE("Every stereo audio segment is rejected as IQ with JSON disabled", "[recording][stereo][segmentation]") {
    RecordingFiles files;
    RecordingOptions options;
    options.writeMetadata = false;
    options.segmentBytes = 16; // Two stereo frames per file.
    const float audio[] = {0.1f, -0.1f, 0.2f, -0.2f, 0.3f, -0.3f};
    WavRecorder writer;
    REQUIRE(writer.start(files.path("audio.wav"), 48000, 2,
                         std::numeric_limits<double>::quiet_NaN(), options));
    REQUIRE(writer.push(audio, 6));
    writer.stop();
    REQUIRE(writer.lastError().empty());
    REQUIRE(writer.bytesWritten() == sizeof(audio));
    for (const auto name : {"audio.wav", "audio.part002.wav"}) {
        auto sidecar = files.path(name); sidecar += ".json";
        REQUIRE_FALSE(std::filesystem::exists(sidecar));
        WavIqSource source(files.path(name), false, false);
        REQUIRE_FALSE(source.isOpen());
        REQUIRE(source.error().find("音频 WAV") != std::string::npos);
    }
}

TEST_CASE("IQ media marker allows audio-rate IQ recordings without a JSON sidecar", "[recording][wav]") {
    RecordingFiles files;
    RecordingOptions options;
    options.writeMetadata = false;
    options.iqProcessing = {false, true};
    const cf32 input[] = {{0.25f, -0.5f}, {0.125f, 0.75f}};
    WavRecorder writer;
    REQUIRE(writer.start(files.path("iq.wav"), 48000, 2, 7100000, options));
    REQUIRE(writer.push(input, 2));
    writer.stop();
    REQUIRE(writer.lastError().empty());
    REQUIRE_FALSE(std::filesystem::exists(files.path("iq.wav.json")));
    WavIqSource source(files.path("iq.wav"), false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.info().sampleRate == Catch::Approx(48000));
    REQUIRE(source.info().centerFrequency == Catch::Approx(7100000));
    REQUIRE(source.info().recordedIqProcessing.has_value());
    REQUIRE_FALSE(source.info().recordedIqProcessing->correction);
    REQUIRE(source.info().recordedIqProcessing->invertSpectrum);
    cf32 output[2];
    REQUIRE(source.read(output, 2) == 2);
    REQUIRE(output[0] == input[0]);
    REQUIRE(output[1] == input[1]);
}

TEST_CASE("Metadata sidecars are optional and existing metadata is never overwritten", "[recording][metadata]") {
    RecordingFiles files;
    WavRecorder writer;
    SECTION("disabled metadata") {
        RecordingOptions options; options.writeMetadata = false;
        REQUIRE(writer.start(files.path("audio.wav"), 48000, 1,
                             std::numeric_limits<double>::quiet_NaN(), options));
        writer.stop();
        REQUIRE(writer.lastError().empty());
        REQUIRE_FALSE(std::filesystem::exists(files.path("audio.wav.json")));
    }
    SECTION("existing sidecar") {
        { std::ofstream existing(files.path("audio.wav.json")); existing << "original metadata"; }
        REQUIRE_FALSE(writer.start(files.path("audio.wav"), 48000, 1));
        REQUIRE_FALSE(writer.lastError().empty());
        REQUIRE(readFile(files.path("audio.wav.json")) == "original metadata");
        REQUIRE_FALSE(std::filesystem::exists(files.path("audio.wav")));
    }
}

TEST_CASE("Bounded recording queue failure is explicit in final metadata", "[recording][metadata]") {
    RecordingFiles files;
    WavRecorder writer;
    REQUIRE(writer.start(files.path("audio.wav"), 48000, 1));
    std::vector<float> tooLarge(16u * 1024u * 1024u / sizeof(float) + 1);
    REQUIRE_FALSE(writer.push(tooLarge.data(), tooLarge.size()));
    writer.stop();
    REQUIRE_FALSE(writer.lastError().empty());
    REQUIRE(writer.bytesWritten() == 0);
    const auto json = readFile(files.path("audio.wav.json"));
    REQUIRE(json.find("\"complete\": false") != std::string::npos);
    expectJsonNumber(json, "recording_frames_dropped", tooLarge.size());
    expectJsonNumber(json, "sample_count", 0);
}

TEST_CASE("Recorder rejects a partial interleaved frame instead of corrupting the WAV", "[recording][stereo]") {
    RecordingFiles files;
    WavRecorder writer;
    REQUIRE(writer.start(files.path("audio.wav"), 48000, 2));
    const float incompleteFrame[] = {1, 2, 3};
    REQUIRE_FALSE(writer.push(incompleteFrame, 3));
    writer.stop();
    REQUIRE_FALSE(writer.lastError().empty());
    REQUIRE(writer.bytesWritten() == 0);
    REQUIRE(readFile(files.path("audio.wav")).size() == 108);
}

TEST_CASE("Audio WAV PCM formats preserve channel counts, alignment and sample scaling", "[recording]") {
    RecordingFiles files;
    WavRecorder recorder;
    RecordingOptions options;
    options.encoding = WavEncoding::Pcm8;
    const auto mono = files.path("mono8.wav");
    const float stereo[] = {-1, -1, -1, 1, 1, 1};
    REQUIRE(recorder.start(mono, 48000, 1, std::numeric_limits<double>::quiet_NaN(), options));
    REQUIRE(recorder.pushStereo(stereo, 6));
    recorder.stop();
    auto bytes = readFile(mono);
    REQUIRE(bytes.size() == 100);
    REQUIRE(little(bytes, 4, 4) == 92);
    REQUIRE(little(bytes, 56, 2) == 1);
    REQUIRE(little(bytes, 58, 2) == 1);
    REQUIRE(little(bytes, 70, 2) == 8);
    REQUIRE(little(bytes, 92, 4) == 3);
    REQUIRE(little(bytes, 96, 4) == 0x00ff8000);
    REQUIRE(recorder.progress().bytes == 3);
    REQUIRE(recorder.progress().seconds == Catch::Approx(3.0 / 48000.0));
    REQUIRE(recorder.progress().droppedFrames == 0);
    const auto monoJson = readFile(files.path("mono8.wav.json"));
    REQUIRE(monoJson.find("\"datatype\": \"uint8\"") != std::string::npos);
    expectJsonNumber(monoJson, "bits_per_sample", 8);

    options.encoding = WavEncoding::Pcm16;
    const auto pcm = files.path("stereo16.wav");
    REQUIRE(recorder.start(pcm, 48000, 2, std::numeric_limits<double>::quiet_NaN(), options));
    REQUIRE(recorder.pushStereo(stereo, 6));
    recorder.stop();
    bytes = readFile(pcm);
    REQUIRE(little(bytes, 56, 2) == 1);
    REQUIRE(little(bytes, 58, 2) == 2);
    REQUIRE(little(bytes, 70, 2) == 16);
    REQUIRE(little(bytes, 92, 4) == 12);
    REQUIRE(little(bytes, 96, 2) == 0x8000);
    REQUIRE(little(bytes, 102, 2) == 0x7fff);
    REQUIRE(readFile(files.path("stereo16.wav.json")).find("\"datatype\": \"int16_le\"") != std::string::npos);
    REQUIRE_FALSE(recorder.start(files.path("mono-iq.wav"), 240000, 1, 100e6, options));
}

TEST_CASE("RF timeline rolls at observed LO or PPM boundaries and preserves signed device time and sample offsets", "[recording]") {
    RecordingFiles files;
    for (bool sidecar : {false,true}) {
        const char* base=sidecar ? "clock" : "embedded";
        auto part = [&](const char* suffix) { return files.directory / (std::string(base)+suffix+".wav"); };
        RecordingOptions options;
        options.segmentBytes=4*sizeof(cf32); options.recordRfBlocks=true; options.writeMetadata=sidecar;
        WavRecorder r; REQUIRE(r.start(part(""),48000,2,91e6,options));
        std::array<cf32,6> data{};
        REQUIRE(r.pushIq(data.data(),data.size(),{91e6,0,-1234567890123456LL}));
        REQUIRE(r.pushIq(data.data(),3,{92e6,0,222222LL}));
        REQUIRE(r.pushIq(data.data(),2,{92e6,2.5,std::nullopt})); r.stop(); REQUIRE(r.lastError().empty());
        struct Part { const char* suffix; unsigned count, start, offset; double center, ppm; std::optional<std::int64_t> time; };
        for (const auto& p : std::initializer_list<Part>{{"",4,0,0,91e6,0,-1234567890123456LL},{".part002",2,4,4,91e6,0,-1234567890123456LL},
                 {".part003",3,6,0,92e6,0,222222LL},{".part004",2,9,0,92e6,2.5,{}}}) {
            WavIqSource wav(part(p.suffix),false,false); REQUIRE(wav.isOpen()); REQUIRE(wav.info().recordedRf);
            const auto rf=*wav.info().recordedRf;
            CHECK(wav.info().centerFrequency==p.center); CHECK(rf.sampleStart==p.start); CHECK(rf.blockOffset==p.offset);
            CHECK(rf.deviceTimeNs==p.time); CHECK(rf.ppm==p.ppm); CHECK(wav.read(data.data(),data.size())==p.count);
            auto json=part(p.suffix); json += ".json"; CHECK(std::filesystem::exists(json)==sidecar);
            if(sidecar) { expectJsonNumber(readFile(json),"sample_start",p.start); expectJsonNumber(readFile(json),"rf_block_sample_offset",p.offset); }
        }
    }
}

TEST_CASE("IQ clock gaps and timestamp availability changes each open a new segment at a fixed frequency", "[recording][segmentation]") {
    RecordingFiles files;
    RecordingOptions options;
    options.recordRfBlocks = true;
    WavRecorder writer;
    constexpr double rate = 1000000;
    constexpr double center = 91e6;
    constexpr std::int64_t epoch = std::numeric_limits<std::int64_t>::max() - 1000000;
    REQUIRE(writer.start(files.path("fixed.wav"), rate, 2, center, options));
    std::array<cf32, 3> samples{};
    for (const auto time : std::initializer_list<std::optional<std::int64_t>>{
             epoch, epoch + 3001, epoch + 16000, std::nullopt, std::nullopt, -9000}) {
        REQUIRE(writer.pushIq(samples.data(), samples.size(), {center, 0, time}));
    }
    writer.stop();
    REQUIRE(writer.lastError().empty());
    struct Part {
        const char* name;
        unsigned start, frames;
        std::optional<std::int64_t> time;
    };
    for (const auto& part : std::initializer_list<Part>{
             {"fixed.wav", 0, 6, epoch}, {"fixed.part002.wav", 6, 3, epoch + 16000},
             {"fixed.part003.wav", 9, 6, std::nullopt}, {"fixed.part004.wav", 15, 3, -9000}}) {
        WavIqSource wav(files.path(part.name), false, false);
        REQUIRE(wav.isOpen());
        REQUIRE(wav.info().recordedRf);
        const auto anchor = *wav.info().recordedRf;
        CHECK(anchor.sampleStart == part.start);
        CHECK(anchor.deviceTimeNs == part.time);
        CHECK(anchor.blockOffset == 0);
        expectJsonNumber(readFile(files.path(part.name).string() + ".json"), "sample_count", part.frames);
    }
    CHECK_FALSE(std::filesystem::exists(files.path("fixed.part005.wav")));
}

TEST_CASE("Compact IQ preserves pre-trigger frames, RF splits and SigMF datatypes", "[recording]") {
    for (auto encoding : {WavEncoding::Pcm8, WavEncoding::Pcm16, WavEncoding::Float32}) {
        for (bool sigmf : {false, true}) {
            RecordingFiles files;
            RecordingOptions opts;
            opts.encoding = encoding; opts.recordRfBlocks = true;
            const unsigned stride = static_cast<unsigned>(encoding) / 4;
            const cf32 samples[] = {{-.75f,.25f},{.5f,-.5f},{1,-1}};
            const RfBlockState rf{95e6, 0, 1000};
            Preroll history;
            history.append(samples, 1, 1e6, 1, rf);
            WavRecorder writer;
            REQUIRE(writer.start(files.path(sigmf ? "a.sigmf-data" : "a.wav"), 1e6, 2, rf.centerHz, opts, history.take()));
            REQUIRE(writer.pushIq(samples + 1, 1, {95e6,0,2000}));
            REQUIRE(writer.pushIq(samples + 2, 1, {96e6,0,3000}));
            writer.stop();
            REQUIRE(writer.lastError().empty());
            REQUIRE(writer.bytesWritten() == 3 * stride);
            if (sigmf) {
                REQUIRE(std::filesystem::file_size(files.path("a.sigmf-data")) == 2 * stride);
                REQUIRE(std::filesystem::file_size(files.path("a.part002.sigmf-data")) == stride);
                auto format = encoding == WavEncoding::Pcm8 ? "cu8" : encoding == WavEncoding::Pcm16 ? "ci16_le" : "cf32_le";
                REQUIRE(readFile(files.path("a.sigmf-meta")).find(format) != std::string::npos);
                const auto bytes = readFile(files.path("a.sigmf-data"));
                cf32 decoded[2];
                REQUIRE(iqFormat(format)->decode(reinterpret_cast<const std::uint8_t*>(bytes.data()),stride,2,decoded));
                REQUIRE(std::abs(decoded[0] - samples[0]) < .006);
                REQUIRE(std::abs(decoded[1] - samples[1]) < .006);
            } else {
                WavIqSource reader(files.path("a.wav"), false, false), next(files.path("a.part002.wav"), false, false);
                REQUIRE(reader.isOpen()); REQUIRE(next.isOpen());
                REQUIRE(next.info().centerFrequency == 96e6);
                cf32 decoded[2]; REQUIRE(reader.read(decoded, 2) == 2);
                REQUIRE(std::abs(decoded[0] - samples[0]) < .006);
                REQUIRE(std::abs(decoded[1] - samples[1]) < .006);
                REQUIRE(next.read(decoded, 1) == 1); REQUIRE(std::abs(decoded[0] - samples[2]) < .006);
            }
        }
    }
}
