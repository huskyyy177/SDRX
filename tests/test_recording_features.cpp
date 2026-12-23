#include "core/SampleSource.h"
#include "core/WavRecorder.h"
#include "app/SigMfImport.h"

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

TEST_CASE("Two source gaps survive preroll, mid-block splits and standalone WAV and SigMF replay","[recording][gaps]") {
    for (const bool sigmf:{false,true}) {
        RecordingFiles files;
        RecordingOptions options;
        options.recordRfBlocks=true; options.writeMetadata=sigmf; options.segmentBytes=8*8;
        cf32 iq[16];
        for (int i=0;i<16;++i) iq[i]={float(i)/16.f,-.25f};
        RfBlockState a{100e6,3,{},100,1,1};
        a.gainDb=12; a.processing.removeDc=true; options.iqProcessing=a.processing;
        auto b=a; b.gap.add(Gap::RemoteFrame,5,1); b.sourceIndex=108;
        b.gainDb=24; b.revision=2; b.sequence=2;
        auto c=b; c.gap={}; c.gap.add(Gap::Device); c.sourceIndex=115;
        c.indexExact=false; c.revision=3; c.sequence=3;
        Preroll history; history.append(iq,3,48000,1,a);
        WavRecorder writer;
        REQUIRE(writer.start(files.path(sigmf ? "g.sigmf-data" : "g.wav"),48000,2,100e6,options,history.take()));
        REQUIRE(writer.pushIq(iq+3,7,b)); REQUIRE(writer.pushIq(iq+10,6,c)); writer.stop();
        REQUIRE(writer.lastError().empty()); CHECK(writer.bytesWritten()==128);
        for (int part:{0,1}) {
            std::unique_ptr<ISampleSource> source;
            if (sigmf) {
                SigMfMetadata metadata; QString error;
                const auto path=files.path(part ? "g.part002.sigmf-meta" : "g.sigmf-meta");
                REQUIRE(loadSigMfMetadata(QString::fromStdWString(path.wstring()),metadata,&error));
                REQUIRE(metadata.settings.timeline.size()==2);
                CHECK(metadata.settings.timeline.front().sessionFrame==part*8);
                source=std::make_unique<RawIqSource>(metadata.dataPath,metadata.settings,false,false);
            } else {
                REQUIRE_FALSE(std::filesystem::exists(files.path("g.wav.json")));
                const auto path=files.path(part ? "g.part002.wav" : "g.wav");
                auto bytes=readFile(path);
                REQUIRE(little(bytes,4,4)+8==bytes.size());
                REQUIRE(bytes.find("sdre")!=std::string::npos);
                source=std::make_unique<WavIqSource>(path,false,false);
            }
            REQUIRE(source->start());
            cf32 out[16]{};
            auto first=source->readBlock(out,16);
            REQUIRE(first==(part ? 2 : 3)); CHECK_FALSE(source->lastReadGap().value());
            auto state=source->lastRecordedState();
            REQUIRE(state); CHECK(state->sourceIndex==(part ? 113 : 100));
            CHECK(state->gainDb==(part ? 24 : 12)); CHECK(state->processing.removeDc);
            REQUIRE(source->readBlock(out+first,16-first)==8-first);
            auto gap=source->lastReadGap().value();
            CHECK(gap.has(part ? Gap::Device : Gap::RemoteFrame));
            CHECK(gap.samples==(part ? 0 : 5)); CHECK(gap.unknown==bool(part));
            REQUIRE(source->lastRecordedState()->indexExact==!part);
            for (int i=0;i<8;++i) CHECK(out[i]==iq[part*8+i]);
            CHECK(source->readBlock(out,16)==0);
            REQUIRE(source->seek(double(first+1)/48000));
            REQUIRE(source->readBlock(out,16)==7-first); CHECK_FALSE(source->lastReadGap().value());
            CHECK(source->lastRecordedState()->sourceIndex==(part ? 116 : 109));
        }
    }
}
TEST_CASE("A rejected writer tail never becomes an acquisition gap","[recording][gaps]") {
    RecordingFiles files;
    WavRecorder w; RecordingOptions o; o.recordRfBlocks=true;
    cf32 one{.125f,-.5f};
    REQUIRE(w.start(files.path("w.wav"),48000,2,90e6,o));
    REQUIRE(w.pushIq(&one,1,{90e6,1,123456789012345LL,7}));
    std::vector<cf32> tooLarge((16u<<20)/sizeof(cf32)+1);
    REQUIRE_FALSE(w.pushIq(tooLarge.data(),tooLarge.size(),{90e6,1,{}})); w.stop();
    const auto text=readFile(files.path("w.wav.json"));
    const auto json=QJsonDocument::fromJson(QByteArray::fromStdString(text)).object();
    const auto events=json["rf_events"].toArray();
    REQUIRE(events.size()==2);
    const auto last=events.last().toObject();
    CHECK(last["core:sample_start"].toInteger()==1);
    const auto rf=last["sdrx:rf"].toObject();
    CHECK(rf["writer_dropped"].toInteger()==qint64(tooLarge.size())); CHECK(rf["gap_mask"].toInt()==0);
    WavIqSource replay(files.path("w.wav"),false,false); cf32 out;
    REQUIRE(replay.readBlock(&out,1)==1); CHECK(out==one); CHECK_FALSE(replay.lastReadGap().value());
    CHECK(replay.lastReadTimeNs()==123456789012345LL);
}

TEST_CASE("Legacy RF anchors retain hardware time without inventing original sample positions","[recording][gaps]") {
    RecordingFiles files;
    constexpr std::int64_t clock=1700000000000000123LL;
    const RfBlockState first{100e6,-3,clock};
    std::array<cf32,32> iq{};
    {
        std::ofstream wav(files.path("old.wav"),std::ios::binary);
        wav_detail::writeHeader(wav,1000000,2,100e6,sizeof(iq),true,{},WavEncoding::Float32,&first,120,7);
        wav.write(reinterpret_cast<const char*>(iq.data()),sizeof(iq));
        std::ofstream raw(files.path("old.sigmf-data"),std::ios::binary);
        raw.write(reinterpret_cast<const char*>(iq.data()),sizeof(iq));
        std::ofstream meta(files.path("old.sigmf-meta"));
        meta<<R"({"global":{"core:version":"1.2.0","core:datatype":"cf32_le","core:sample_rate":1000000},
            "captures":[{"core:sample_start":0,"core:frequency":100000000,"sdrx:device_time_ns":"1700000000000000123","sdrx:block_sample_offset":7}]})";
    }
    SigMfMetadata meta;
    REQUIRE(loadSigMfMetadata(QString::fromStdWString(files.path("old.sigmf-meta").wstring()),meta));
    WavIqSource wav(files.path("old.wav"),false,false);
    RawIqSource raw(meta.dataPath,meta.settings,false,false);
    for (auto* source:std::array<ISampleSource*,2>{&wav,&raw}) {
        REQUIRE(source->readBlock(iq.data(),5)==5);
        CHECK(source->lastReadTimeNs()==clock+7000);
        REQUIRE(source->lastRecordedState());
        CHECK_FALSE(source->lastRecordedState()->sourceIndex);
        CHECK_FALSE(source->lastRecordedState()->indexExact);
        REQUIRE(source->readBlock(iq.data(),5)==5);
        CHECK(source->lastReadTimeNs()==clock+12000);
    }
    CHECK_FALSE(raw.info().recordedIqProcessing);
    CHECK(wav.lastRecordedState()->ppm==-3.);
    meta.captures.front().legacyAnchor.reset();
    meta.captures.front().end=16*sizeof(cf32);
    auto second=meta.captures.front();
    second.start=16; second.begin=16*sizeof(cf32); second.end=32*sizeof(cf32);
    meta.captures.push_back(second);
    RfBlockState state=first;
    state.sourceIndex=400; state.gap.add(Gap::NetworkPacket,4);
    meta.timeline={{0,120,state}};
    REQUIRE(meta.select(1,0));
    REQUIRE(meta.settings.timeline.size()==1);
    const auto& selected=meta.settings.timeline.front();
    CHECK(selected.offset==0); CHECK(selected.sessionFrame==136);
    CHECK(selected.rf.deviceTimeNs==clock+16000);
    CHECK(selected.rf.sourceIndex==416);
    CHECK_FALSE(selected.rf.gap);
}

TEST_CASE("An injected disk stall does not block IQ acquisition and the writer seals the last complete frame","[recording][slowdisk]") {
    RecordingFiles files;
    std::atomic<bool> entered=false,release=false;
    const auto producer=std::this_thread::get_id();
    std::atomic<bool> onProducer=false;
    WavRecorder writer([&](std::size_t bytes) {
        onProducer=std::this_thread::get_id()==producer;
        entered=true;
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        while (!release && std::chrono::steady_clock::now()<until) std::this_thread::yield();
        return std::min<std::size_t>(bytes,7*4+3); // three bytes of an incomplete CI16 frame
    });
    RecordingOptions options;options.encoding=WavEncoding::Pcm16;options.recordRfBlocks=true;
    const auto path=files.path("interrupted.wav");
    REQUIRE(writer.start(path,240000,2,90e6,options));
    std::vector<cf32> block(4096,{.5f,-.75f});
    REQUIRE(writer.pushIq(block.data(),block.size(),{90e6}));
    auto until=std::chrono::steady_clock::now()+std::chrono::seconds(1);
    while (!entered && std::chrono::steady_clock::now()<until) std::this_thread::yield();
    REQUIRE(entered);CHECK_FALSE(onProducer);
    for (int k=0;k<32;++k) REQUIRE(writer.pushIq(block.data(),block.size(),{90e6}));
    CHECK(writer.progress().queueBytes==32*block.size()*sizeof(cf32));
    writer.finish();release=true;writer.stop();
    const auto progress=writer.progress();
    CHECK(progress.droppedFrames==33*block.size()-7);
    CHECK(progress.bytes==7*4);CHECK(progress.peakQueueBytes==32*block.size()*8);
    CHECK(progress.queueBytes==0);
    CHECK_FALSE(writer.lastError().empty());
    WavIqSource source(path,false,false);REQUIRE(source.isOpen());
    std::array<cf32,20> data{};
    REQUIRE(source.readBlock(data.data(),data.size())==7);
    CHECK(data.front()==block.front());CHECK(source.readBlock(data.data(),data.size())==0);
    WavRecorder replacement;CHECK_FALSE(replacement.start(path,240000,2,90e6));
}

TEST_CASE("Preroll catch-up is timed and the live byte ring wraps independently of the output encoding","[recording][slowdisk]") {
    RecordingFiles files;
    RecordingOptions options;options.encoding=WavEncoding::Pcm8;options.recordRfBlocks=true;
    Preroll prefix;
    std::vector<cf32> block(65537,{-.25f,.5f});
    RfBlockState clock{97e6,0,1000,0};clock.captureUtcNs=1750000000123456789LL;
    prefix.append(block.data(),block.size(),1e6,2,clock);
    std::atomic_bool first=true;
    WavRecorder writer([&](std::size_t n) {
        if (first.exchange(false)) std::this_thread::sleep_for(std::chrono::milliseconds(15));
        return n;
    });
    const auto path=files.path("ring.sigmf-data");
    REQUIRE(writer.start(path,1e6,2,97e6,options,prefix.take()));
    for (int i=1;i<=41;++i) {
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        while (writer.progress().queueBytes>(4u<<20) && std::chrono::steady_clock::now()<until)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        REQUIRE(writer.pushIq(block.data(),block.size(),advanceRf(clock,i*block.size(),1e6)));
    }
    writer.stop();
    INFO(writer.lastError());
    CHECK(writer.lastError().empty());CHECK(writer.progress().droppedFrames==0);
    CHECK(writer.progress().catchupMs>=10.);
    CHECK(writer.progress().bytes==42*block.size()*2);
    SigMfMetadata metadata;QString message;
    REQUIRE(loadSigMfMetadata(QString::fromStdWString(files.path("ring.sigmf-meta").wstring()),metadata,&message));
    CHECK(metadata.settings.captureUtcNs==clock.captureUtcNs);
    REQUIRE(metadata.settings.timeline.size()==1);
    CHECK(metadata.settings.timeline.front().rf.captureUtcNs==clock.captureUtcNs);
    RawIqSource replay(path,metadata.settings,false,false);
    REQUIRE(replay.start());
    for (int i=0;i<42;++i) {
        REQUIRE(replay.readBlock(block.data(),block.size())==std::ptrdiff_t(block.size()));
        CHECK(block.front()==cf32((96.f-127.5f)/128.f,(192.f-127.5f)/128.f));CHECK(block.back()==block.front());
        REQUIRE(replay.lastRecordedState());
        CHECK(replay.lastRecordedState()->captureUtcNs==advanceRf(clock,i*block.size(),1e6).captureUtcNs);
    }
}
