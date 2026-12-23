#include "core/SampleSource.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <bit>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <thread>
#include <vector>

using namespace sdrx;

namespace {
struct TemporaryRaw {
    std::filesystem::path directory = std::filesystem::temp_directory_path()
        / ("sdrx-raw-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TemporaryRaw() { std::filesystem::create_directory(directory); }
    ~TemporaryRaw() { std::error_code error; std::filesystem::remove_all(directory, error); }
    std::filesystem::path path() const { return directory / "samples.raw"; }
    void write(const std::vector<std::uint8_t>& bytes) const {
        std::ofstream file(path(), std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
};
void appendFloat(std::vector<std::uint8_t>& bytes, float value) {
    const auto raw = std::bit_cast<std::uint32_t>(value);
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(static_cast<std::uint8_t>(raw >> (8 * i)));
}
}

TEST_CASE("RAW IQ decodes all four supported interleaved formats", "[raw]") {
    TemporaryRaw file;
    RawIqSettings settings{240000, 433920000, "cf32_le"};
    std::array<cf32, 2> expected;
    SECTION("little endian float32 preserves samples") {
        std::vector<std::uint8_t> bytes;
        for (const float value : {0.25f, -0.5f, 2.0f, -1.0f}) appendFloat(bytes, value);
        file.write(bytes); expected = {cf32(0.25f, -0.5f), cf32(2.0f, -1.0f)};
    }
    SECTION("little endian signed int16 preserves I Q order and full range") {
        settings.format = "ci16_le";
        file.write({0,128,255,127,0,64,0,192});
        expected = {cf32(-1.0f, 32767.0f / 32768.0f), cf32(.5f, -.5f)};
    }
    SECTION("signed int8") {
        settings.format = "ci8";
        file.write({128,127,64,192});
        expected = {cf32(-1.0f, 127.0f / 128.0f), cf32(.5f, -.5f)};
    }
    SECTION("unsigned int8 is centered at half scale") {
        settings.format = "cu8";
        file.write({0,255,127,128});
        expected = {cf32(-127.5f / 128.0f, 127.5f / 128.0f), cf32(-.5f / 128.0f, .5f / 128.0f)};
    }
    RawIqSource source(file.path(), settings, false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.info().sampleRate == 240000);
    REQUIRE(source.info().centerFrequency == 433920000);
    std::array<cf32, 3> samples;
    REQUIRE(source.read(samples.data(), samples.size()) == 2);
    REQUIRE(samples[0] == expected[0]); REQUIRE(samples[1] == expected[1]);
    REQUIRE(source.endOfStream());
    REQUIRE(source.durationSeconds() == Catch::Approx(2.0 / 240000));
}

TEST_CASE("RAW IQ seeks loops and excludes non sample headers and trailers", "[raw]") {
    TemporaryRaw file;
    file.write({99,88,77, 0,128, 64,192, 127,255, 1,2,3,4});
    RawIqSettings settings{1000, 7100000, "ci8", 3, 4};
    RawIqSource source(file.path(), settings, true, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.durationSeconds() == Catch::Approx(.003));
    REQUIRE(source.seek(.001));
    REQUIRE(source.positionSeconds() == Catch::Approx(.001));
    std::array<cf32, 5> samples;
    REQUIRE(source.read(samples.data(), samples.size()) == 5);
    REQUIRE(samples[0] == cf32(.5f, -.5f));
    REQUIRE(samples[1] == cf32(127.0f / 128, -1.0f / 128));
    REQUIRE(samples[2] == cf32(0, -1));
    REQUIRE(samples[3] == samples[0]); REQUIRE(samples[4] == samples[1]);
    REQUIRE(source.positionSeconds() == Catch::Approx(.003));
    REQUIRE_FALSE(source.endOfStream());
    REQUIRE(source.setCenterFrequency(7200000));
    REQUIRE(source.info().centerFrequency == 7200000);
    REQUIRE_FALSE(source.setCenterFrequency(std::numeric_limits<double>::infinity()));
    REQUIRE_FALSE(source.seek(std::numeric_limits<double>::quiet_NaN()));
    REQUIRE(source.seek(-50));
    REQUIRE(source.positionSeconds() == 0);
}

TEST_CASE("RAW IQ rejects invalid parameters and incomplete data before playback", "[raw]") {
    TemporaryRaw file;
    file.write({0,0,0,0,0,0,0,0});
    RawIqSettings settings;
    SECTION("empty") { file.write({}); }
    SECTION("truncated IQ frame") { file.write({0,0,0,0}); }
    SECTION("unsupported datatype") { settings.format = "rf32_be"; }
    SECTION("zero sample rate") { settings.sampleRate = 0; }
    SECTION("nan sample rate") { settings.sampleRate = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("too high sample rate") { settings.sampleRate = 100000001; }
    SECTION("invalid center") { settings.centerFrequency = -1; }
    SECTION("offset out of bounds") { settings.dataOffsetBytes = 9; }
    SECTION("trailing bytes out of bounds") { settings.trailingBytes = std::numeric_limits<std::uint64_t>::max(); }
    SECTION("offset plus trailer out of bounds") { settings.dataOffsetBytes = 4; settings.trailingBytes = 5; }
    RawIqSource source(file.path(), settings, false, false);
    REQUIRE_FALSE(source.isOpen());
    REQUIRE_FALSE(source.error().empty());
    std::string error;
    REQUIRE_FALSE(source.start(&error)); REQUIRE_FALSE(error.empty());
}

TEST_CASE("RAW float samples reject NaN and infinity at read time", "[raw]") {
    TemporaryRaw file;
    std::vector<std::uint8_t> bytes;
    float invalid = std::numeric_limits<float>::quiet_NaN();
    SECTION("NaN") { invalid = std::numeric_limits<float>::quiet_NaN(); }
    SECTION("infinity") { invalid = std::numeric_limits<float>::infinity(); }
    appendFloat(bytes, .25f); appendFloat(bytes, invalid); file.write(bytes);
    RawIqSource source(file.path(), {}, false, false);
    REQUIRE(source.isOpen());
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == -1);
    REQUIRE_FALSE(source.lastError().empty());
}

TEST_CASE("RAW reads detect post open truncation", "[raw]") {
    TemporaryRaw file;
    file.write(std::vector<std::uint8_t>(32));
    RawIqSource source(file.path(), {}, false, false);
    REQUIRE(source.isOpen());
    std::filesystem::resize_file(file.path(), 8);
    std::array<cf32, 4> samples;
    REQUIRE(source.read(samples.data(), samples.size()) == -1);
    REQUIRE_FALSE(source.lastError().empty());
}

TEST_CASE("RAW paced playback cancels and restarts promptly", "[raw]") {
    TemporaryRaw file;
    std::vector<std::uint8_t> bytes(4096 * 2);
    bytes[2] = 64;
    file.write(bytes);
    RawIqSource source(file.path(), {1000, 0, "ci8"}, true, true);
    REQUIRE(source.isOpen());
    REQUIRE(source.seek(.001));
    auto reader = std::async(std::launch::async, [&] {
        std::vector<cf32> samples(4100); return source.read(samples.data(), samples.size());
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    source.requestStop();
    REQUIRE(reader.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready);
    REQUIRE(reader.get() == 0);
    REQUIRE(source.positionSeconds() == Catch::Approx(.001));
    REQUIRE(source.start());
    cf32 resumed;
    REQUIRE(source.read(&resumed, 1) == 1);
    REQUIRE(resumed == cf32(.5f, 0.f));
    REQUIRE(source.seek(0)); REQUIRE(source.start());
    source.requestStop();
    cf32 sample; REQUIRE(source.read(&sample, 1) == 0);
}

TEST_CASE("SDRangel recordings validate header CRC, framing and signed sample normalization", "[sdriq]") {
    TemporaryRaw file;
    // Generated independently using struct.pack('<IQQII') and zlib.crc32.
    std::vector<std::uint8_t> bytes{0x80,0xa9,0x03,0x00,0x00,0xe1,0xf5,0x05,0x00,0x00,0x00,0x00,0x00,0x30,0xfd,0x77,0x90,0x01,0x00,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xee,0x43,0x8d,0xd7};
    cf32 expected(-0.5f, 0.25f);
    bool valid = true;
    SECTION("signed 16 bit IQ") { bytes.insert(bytes.end(), {0x00,0xc0,0x00,0x20}); }
    SECTION("signed 24 bit in 32 bit lanes") {
        bytes = {0x80,0xa9,0x03,0x00,0x00,0xe1,0xf5,0x05,0x00,0x00,0x00,0x00,0x00,0x30,0xfd,0x77,0x90,0x01,0x00,0x00,0x18,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x5b,0x58,0x68,0x04};
        bytes.insert(bytes.end(), {0,0,0xc0,0xff,0,0,0x20,0});
    }
    SECTION("unsupported bit depth with a valid checksum") { bytes = {0x80,0xa9,0x03,0x00,0x00,0xe1,0xf5,0x05,0x00,0x00,0x00,0x00,0x00,0x30,0xfd,0x77,0x90,0x01,0x00,0x00,0x0c,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x8a,0x67,0x99,0xfc}; bytes.resize(40); valid = false; }
    SECTION("truncated header") { bytes.resize(31); valid = false; }
    SECTION("data changed after CRC") { bytes[1] ^= 1; bytes.resize(36); valid = false; }
    SECTION("missing payload") { valid = false; }
    SECTION("last IQ pair incomplete") { bytes.resize(39); valid = false; }
    file.write(bytes);
    RawIqSettings settings;
    std::string error;
    REQUIRE(readSdrIqHeader(file.path(), settings, error) == valid);
    REQUIRE(error.empty() == valid);
    if (valid) {
        REQUIRE(settings.centerFrequency == 100000000);
        REQUIRE(settings.sampleRate == 240000);
        RawIqSource source(file.path(), settings, false, false);
        cf32 sample;
        REQUIRE(source.read(&sample, 1) == 1);
        REQUIRE(sample == expected);
        REQUIRE(source.seek(0));
        REQUIRE(source.read(&sample, 1) == 1);
        REQUIRE(sample == expected);
    }
}
