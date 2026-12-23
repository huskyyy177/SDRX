#include "core/SampleSource.h"
#include "core/WavRecorder.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <bit>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <iterator>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#endif

using namespace sdrx;

namespace {
struct TemporaryWav {
    std::filesystem::path directory = std::filesystem::temp_directory_path()
        / ("sdrx-wav-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TemporaryWav() { std::filesystem::create_directory(directory); }
    ~TemporaryWav() { std::error_code error; std::filesystem::remove_all(directory, error); }
    std::filesystem::path path() const { return directory / "test.wav"; }
};
void put16(std::ofstream& file, std::uint16_t value) {
    file.put(static_cast<char>(value & 255)); file.put(static_cast<char>(value >> 8));
}
void put32(std::ofstream& file, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) file.put(static_cast<char>((value >> (8 * i)) & 255));
}
void put64(std::ofstream& file, std::uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) file.put(static_cast<char>((value >> (8 * i)) & 255));
}
std::uint64_t getLittle(const std::string& data, std::size_t offset, unsigned bytes) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= std::uint64_t(static_cast<unsigned char>(data[offset + i])) << (i * 8);
    return value;
}
void makeRf64(const std::filesystem::path& path, bool lengthTable = false) {
    std::ofstream file(path, std::ios::binary);
    file.write("RF64", 4); put32(file, 0xffffffffu); file.write("WAVEds64", 8); put32(file, lengthTable ? 40 : 28);
    put64(file, lengthTable ? 104 : 80); put64(file, 8); put64(file, 1); put32(file, lengthTable ? 1 : 0);
    if (lengthTable) { file.write("JUNK", 4); put64(file, 4); }
    file.write("fmt ", 4); put32(file, 16); put16(file, 3); put16(file, 2);
    put32(file, 240000); put32(file, 1920000); put16(file, 8); put16(file, 32);
    if (lengthTable) { file.write("JUNK", 4); put32(file, 0xffffffffu); put32(file, 0); }
    file.write("data", 4); put32(file, 0xffffffffu);
    put32(file, std::bit_cast<std::uint32_t>(0.25f)); put32(file, std::bit_cast<std::uint32_t>(-0.5f));
}
void makeWav(const std::filesystem::path& path, std::uint32_t rate, const std::vector<std::uint8_t>& data,
             unsigned format = 1, unsigned bits = 16, unsigned align = 4) {
    std::ofstream file(path, std::ios::binary);
    file.write("RIFF", 4); put32(file, static_cast<std::uint32_t>(36 + data.size()));
    file.write("WAVEfmt ", 8); put32(file, 16); put16(file, static_cast<std::uint16_t>(format)); put16(file, 2);
    put32(file, rate); put32(file, rate * align); put16(file, static_cast<std::uint16_t>(align));
    put16(file, static_cast<std::uint16_t>(bits)); file.write("data", 4); put32(file, static_cast<std::uint32_t>(data.size()));
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}
}

TEST_CASE("WAV IQ source reads the bundled demo recording", "[wav]") {
    REQUIRE(std::filesystem::exists(SDRX_DEMO_WAV));

    WavIqSource source(std::filesystem::path(SDRX_DEMO_WAV), false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.info().sampleRate == Catch::Approx(240000.0));

    std::vector<cf32> buffer(4096);
    std::uint64_t total = 0;
    for (;;) {
        const std::ptrdiff_t count = source.read(buffer.data(), buffer.size());
        REQUIRE(count >= 0);
        if (count == 0) {
            break;
        }
        total += static_cast<std::uint64_t>(count);
        for (std::ptrdiff_t i = 0; i < count; ++i) {
            REQUIRE(std::isfinite(buffer[static_cast<std::size_t>(i)].real()));
            REQUIRE(std::isfinite(buffer[static_cast<std::size_t>(i)].imag()));
        }
    }
    REQUIRE(total == 1200000);
}

TEST_CASE("WAV IQ source loops back to the first sample", "[wav]") {
    WavIqSource source(std::filesystem::path(SDRX_DEMO_WAV), true, false);
    REQUIRE(source.isOpen());

    constexpr std::size_t totalSamples = 1200000;
    std::vector<cf32> first(256);
    REQUIRE(source.read(first.data(), first.size()) == static_cast<std::ptrdiff_t>(first.size()));

    std::vector<cf32> buffer(4096);
    std::size_t consumed = first.size();
    while (consumed < totalSamples) {
        const std::size_t wanted = std::min<std::size_t>(buffer.size(), totalSamples - consumed);
        const std::ptrdiff_t count = source.read(buffer.data(), wanted);
        REQUIRE(count == static_cast<std::ptrdiff_t>(wanted));
        consumed += static_cast<std::size_t>(count);
    }

    std::vector<cf32> wrapped(256);
    REQUIRE(source.read(wrapped.data(), wrapped.size()) == static_cast<std::ptrdiff_t>(wrapped.size()));
    for (std::size_t i = 0; i < wrapped.size(); ++i) {
        REQUIRE(std::abs(wrapped[i].real() - first[i].real()) < 1.0e-6f);
        REQUIRE(std::abs(wrapped[i].imag() - first[i].imag()) < 1.0e-6f);
    }
}

TEST_CASE("Unmarked third-party stereo IQ remains loadable at audio sample rates", "[wav]") {
    TemporaryWav file;
    SECTION("16-bit PCM") { makeWav(file.path(), 48000, {0, 32, 0, 192}); }
    SECTION("32-bit float") {
        makeWav(file.path(), 48000, {0, 0, 128, 62, 0, 0, 0, 191}, 3, 32, 8);
    }
    WavIqSource source(file.path(), false, false);
    REQUIRE(source.isOpen());
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == 1);
    REQUIRE(sample == cf32(0.25f, -0.5f));
}

TEST_CASE("Legacy SDRX center-frequency chunk remains compatible without a media marker", "[wav]") {
    TemporaryWav file;
    makeWav(file.path(), 48000, {0, 32, 0, 192});
    {
        std::ofstream edit(file.path(), std::ios::binary | std::ios::in);
        edit.seekp(0, std::ios::end);
        edit.write("sdrx", 4); put32(edit, 8); put64(edit, std::bit_cast<std::uint64_t>(7100000.0));
        edit.seekp(4); put32(edit, 56);
    }
    WavIqSource source(file.path(), false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.info().centerFrequency == Catch::Approx(7100000));
    REQUIRE_FALSE(source.info().recordedIqProcessing.has_value());
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == 1);
    REQUIRE(sample == cf32(0.25f, -0.5f));
}

TEST_CASE("Unknown IQ processing extensions preserve sample data and center frequency", "[wav][recording]") {
    TemporaryWav file;
    {
        std::ofstream output(file.path(), std::ios::binary);
        REQUIRE(wav_detail::writeFloatHeader(output, 48000, 2, 7100000, 8, true, IqProcessing{true, true}) == 132);
        put32(output, std::bit_cast<std::uint32_t>(0.25f)); put32(output, std::bit_cast<std::uint32_t>(-0.5f));
    }
    {
        std::ofstream edit(file.path(), std::ios::binary | std::ios::in);
        SECTION("future version") { edit.seekp(116); put32(edit, 2); }
        SECTION("unknown flags") { edit.seekp(120); put32(edit, 0x80000003u); }
    }
    WavIqSource source(file.path(), false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.info().centerFrequency == Catch::Approx(7100000));
    REQUIRE_FALSE(source.info().recordedIqProcessing.has_value());
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == 1);
    REQUIRE(sample == cf32(0.25f, -0.5f));
}

TEST_CASE("WAV audio type is rejected even when its marker follows sample data", "[wav]") {
    TemporaryWav file;
    makeWav(file.path(), 48000, {0, 32, 0, 192});
    {
        std::ofstream edit(file.path(), std::ios::binary | std::ios::in);
        edit.seekp(0, std::ios::end);
        edit.write("sdrt", 4); put32(edit, 8); put32(edit, 1); put32(edit, 1);
        edit.seekp(4); put32(edit, 56);
    }
    WavIqSource source(file.path(), false, false);
    REQUIRE_FALSE(source.isOpen());
    REQUIRE(source.error().find("音频 WAV") != std::string::npos);
}

TEST_CASE("Malformed or unsupported WAV media markers cannot silently become IQ", "[wav]") {
    TemporaryWav file;
    {
        std::ofstream output(file.path(), std::ios::binary);
        wav_detail::writeFloatHeader(output, 48000, 2, 7100000, 8);
        put32(output, 0); put32(output, 0);
    }
    std::ofstream edit(file.path(), std::ios::binary | std::ios::in);
    SECTION("truncated marker") { edit.seekp(88); put32(edit, 4); }
    SECTION("unknown version") { edit.seekp(92); put32(edit, 99); }
    SECTION("unknown media type") { edit.seekp(96); put32(edit, 99); }
    SECTION("audio marker overrides an RF center chunk") { edit.seekp(96); put32(edit, 1); }
    edit.close();
    WavIqSource source(file.path(), false, false);
    REQUIRE_FALSE(source.isOpen());
    REQUIRE_FALSE(source.error().empty());
}

TEST_CASE("RF64 honors the embedded audio type marker", "[wav][rf64]") {
    TemporaryWav file;
    {
        std::ofstream output(file.path(), std::ios::binary);
        const auto offset = wav_detail::writeFloatHeader(output, 48000, 2, 0, 8, false);
        put32(output, 0); put32(output, 0);
        output.seekp(0); output.write("RF64", 4); put32(output, 0xffffffffu);
        output.seekp(12); output.write("ds64", 4);
        output.seekp(20); put64(output, offset); put64(output, 8); put64(output, 1);
        output.seekp(static_cast<std::streamoff>(offset - 4)); put32(output, 0xffffffffu);
    }
    WavIqSource source(file.path(), false, false);
    REQUIRE_FALSE(source.isOpen());
    REQUIRE(source.error().find("音频 WAV") != std::string::npos);
}

TEST_CASE("Malformed WAV metadata is rejected before constructing DSP", "[wav]") {
    TemporaryWav file;
    SECTION("zero sampling rate") { makeWav(file.path(), 0, {0,0,0,0}); }
    SECTION("sampling rate exceeds supported range") { makeWav(file.path(), 100000001, {0,0,0,0}); }
    SECTION("incomplete IQ frame") { makeWav(file.path(), 240000, {0,0,0,0,0}); }
    SECTION("incorrect block alignment") { makeWav(file.path(), 240000, {0,0,0,0}, 1, 16, 2); }
    SECTION("truncated file") {
        makeWav(file.path(), 240000, {0,0,0,0});
        std::filesystem::resize_file(file.path(), 46);
    }
    WavIqSource source(file.path(), false, false);
    REQUIRE_FALSE(source.isOpen());
    REQUIRE_FALSE(source.error().empty());
}

TEST_CASE("WAV seeking updates position and returns the selected IQ samples", "[wav]") {
    WavIqSource source(std::filesystem::path(SDRX_DEMO_WAV), false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.durationSeconds() == Catch::Approx(5.0));
    std::vector<cf32> reference(240128);
    REQUIRE(source.read(reference.data(), reference.size()) == static_cast<std::ptrdiff_t>(reference.size()));
    REQUIRE(source.seek(1.0));
    REQUIRE(source.positionSeconds() == Catch::Approx(1.0));
    std::vector<cf32> selected(128);
    REQUIRE(source.read(selected.data(), selected.size()) == 128);
    REQUIRE(source.positionSeconds() == Catch::Approx(1.0 + 128.0 / 240000.0));
    for (std::size_t i = 0; i < selected.size(); ++i) REQUIRE(selected[i] == reference[240000 + i]);
    REQUIRE(source.seek(999.0));
    REQUIRE(source.read(selected.data(), selected.size()) == 0);
    REQUIRE(source.endOfStream());
    REQUIRE(source.seek(0.0));
    REQUIRE_FALSE(source.endOfStream());
    REQUIRE_FALSE(source.seek(std::numeric_limits<double>::quiet_NaN()));
}

TEST_CASE("WAV pacing is cancelled without waiting for a long block", "[wav]") {
    TemporaryWav file;
    std::vector<std::uint8_t> bytes(4096 * 4);
    bytes[5] = 64;
    makeWav(file.path(), 1000, bytes);
    WavIqSource source(file.path(), false, true);
    REQUIRE(source.isOpen());
    REQUIRE(source.seek(.001));
    auto read = std::async(std::launch::async, [&] { std::vector<cf32> samples(4096); return source.read(samples.data(), samples.size()); });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    source.requestStop();
    REQUIRE(read.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready);
    REQUIRE(read.get() == 0);
    REQUIRE(source.positionSeconds() == Catch::Approx(.001));
    REQUIRE_FALSE(source.endOfStream());
    REQUIRE(source.start());
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == 1);
    REQUIRE(sample == cf32(.5f, 0.f));
}

TEST_CASE("Floating IQ WAV rejects nonfinite samples", "[wav]") {
    TemporaryWav file;
    std::vector<std::uint8_t> data(8);
    const auto bits = std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN());
    for (unsigned i = 0; i < 4; ++i) data[i] = static_cast<std::uint8_t>(bits >> (8 * i));
    makeWav(file.path(), 240000, data, 3, 32, 8);
    WavIqSource source(file.path(), false, false);
    REQUIRE(source.isOpen());
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == -1);
    REQUIRE_FALSE(source.lastError().empty());
}

TEST_CASE("IQ recording round trips samples and RF center metadata", "[wav][recording]") {
    TemporaryWav file;
    std::vector<cf32> input(4096);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = cf32(static_cast<float>(i) / 8192.0f, -static_cast<float>(i) / 16384.0f);
    WavRecorder writer;
    REQUIRE(writer.start(file.path(), 240000, 2, 433920000.0));
    REQUIRE(writer.push(input.data(), input.size()));
    writer.stop();
    REQUIRE_FALSE(writer.active());
    REQUIRE(writer.lastError().empty());
    WavIqSource source(file.path(), false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.info().centerFrequency == Catch::Approx(433920000.0));
    REQUIRE(source.durationSeconds() == Catch::Approx(input.size() / 240000.0));
    std::vector<cf32> output(input.size() + 1);
    REQUIRE(source.read(output.data(), output.size()) == static_cast<std::ptrdiff_t>(input.size()));
    for (std::size_t i = 0; i < input.size(); ++i) REQUIRE(output[i] == input[i]);
    REQUIRE(source.read(output.data(), 1) == 0);
    REQUIRE_FALSE(writer.start(file.path(), 240000, 2));
    REQUIRE_FALSE(writer.lastError().empty());
}

TEST_CASE("RF64 reads a small file using ds64 lengths", "[wav][rf64]") {
    TemporaryWav file;
    makeRf64(file.path());
    SECTION("64-bit extended lengths") {}
    SECTION("additional chunk length table") { makeRf64(file.path(), true); }
    SECTION("32-bit lengths take precedence when no sentinel is present") {
        std::ofstream edit(file.path(), std::ios::binary | std::ios::in);
        edit.seekp(4); put32(edit, 80);
        edit.seekp(20); put64(edit, std::numeric_limits<std::uint64_t>::max());
        edit.seekp(28); put64(edit, std::numeric_limits<std::uint64_t>::max());
        edit.seekp(76); put32(edit, 8);
    }
    WavIqSource source(file.path(), false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.durationSeconds() == Catch::Approx(1.0 / 240000));
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == 1);
    REQUIRE(sample == cf32(0.25f, -0.5f));
    REQUIRE(source.read(&sample, 1) == 0);
}

TEST_CASE("Malformed RF64 extended sizes are rejected", "[wav][rf64]") {
    TemporaryWav file;
    makeRf64(file.path());
    std::ofstream edit(file.path(), std::ios::binary | std::ios::in);
    SECTION("missing ds64") { edit.seekp(12); edit.write("JUNK", 4); }
    SECTION("short ds64 payload") { edit.seekp(16); put32(edit, 27); }
    SECTION("truncated size table") { edit.seekp(44); put32(edit, 1); }
    SECTION("oversized RIFF length") { edit.seekp(20); put64(edit, std::numeric_limits<std::uint64_t>::max()); }
    SECTION("oversized data length") { edit.seekp(28); put64(edit, std::numeric_limits<std::uint64_t>::max()); }
    SECTION("unresolved sentinel chunk") { edit.seekp(72); edit.write("JUNK", 4); }
    SECTION("RIFF length truncates last frame") { edit.seekp(4); put32(edit, 79); }
    edit.close();
    WavIqSource source(file.path(), false, false);
    REQUIRE_FALSE(source.isOpen());
    REQUIRE_FALSE(source.error().empty());
}

TEST_CASE("WAV recording header upgrades at the RIFF boundary without moving samples", "[wav][recording][rf64]") {
    constexpr std::uint64_t sentinel = 0xffffffffu;
    const std::pair<unsigned, bool> cases[] = {{1, false}, {2, false}, {2, true}};
    for (const auto [channels, iq] : cases) {
        const std::uint64_t offset = iq ? 132 : 108;
        // Largest aligned sample data that still has a representable RIFF size.
        const auto smallBytes = (sentinel - (offset - 8) - 1) / (channels * 4) * (channels * 4);
        for (const auto bytes : {smallBytes, smallBytes + channels * 4, std::uint64_t{1} << 36}) {
            std::ostringstream header(std::ios::binary);
            REQUIRE(wav_detail::writeFloatHeader(header, 240000, channels, 433920000, bytes, iq, IqProcessing{}) == offset);
            const auto data = header.str();
            REQUIRE(data.size() == offset);
            const bool large = offset + bytes - 8 >= sentinel;
            REQUIRE(data.substr(0, 4) == (large ? "RF64" : "RIFF"));
            REQUIRE(data.substr(12, 4) == (large ? "ds64" : "JUNK"));
            REQUIRE(data.substr(84, 4) == "sdrt");
            REQUIRE(getLittle(data, 96, 4) == (iq ? 2u : 1u));
            REQUIRE(getLittle(data, 4, 4) == (large ? sentinel : offset + bytes - 8));
            REQUIRE(getLittle(data, offset - 4, 4) == (large ? sentinel : bytes));
            if (large) {
                REQUIRE(getLittle(data, 20, 8) == offset + bytes - 8);
                REQUIRE(getLittle(data, 28, 8) == bytes);
                REQUIRE(getLittle(data, 36, 8) == bytes / (channels * 4));
            }
        }
    }
}

TEST_CASE("RF64 seeks beyond four GiB in a sparse IQ recording", "[wav][recording][rf64]") {
    TemporaryWav file;
#ifdef _WIN32
    const auto handle = CreateFileW(file.path().c_str(), GENERIC_WRITE, 0, nullptr,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(handle != INVALID_HANDLE_VALUE);
    DWORD returned = 0;
    const bool sparse = DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) != 0;
    CloseHandle(handle);
    if (!sparse) SKIP("Test filesystem does not support sparse files");
#endif
    constexpr std::uint64_t bytes = (std::uint64_t{1} << 32) + 8;
    {
        std::ofstream output(file.path(), std::ios::binary);
        const auto offset = wav_detail::writeFloatHeader(output, 240000, 2, 433920000, bytes, true, IqProcessing{true, false});
        output.seekp(static_cast<std::streamoff>(offset + bytes - 8));
        put32(output, std::bit_cast<std::uint32_t>(0.25f)); put32(output, std::bit_cast<std::uint32_t>(-0.5f));
        REQUIRE(output.good());
    }
    WavIqSource source(file.path(), false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.info().centerFrequency == Catch::Approx(433920000));
    REQUIRE(source.info().recordedIqProcessing.has_value());
    REQUIRE(source.info().recordedIqProcessing->correction);
    REQUIRE_FALSE(source.info().recordedIqProcessing->invertSpectrum);
    REQUIRE(source.durationSeconds() == Catch::Approx(double(bytes / 8) / 240000));
    REQUIRE(source.seek(double(bytes / 8 - 1) / 240000));
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == 1);
    REQUIRE(sample == cf32(0.25f, -0.5f));
    REQUIRE(source.read(&sample, 1) == 0);
}

TEST_CASE("Low-rate WFM demo omits reference carriers that would alias into its channel", "[wav][demo]") {
    std::vector<cf32> samples(4096);
    DemoSource source(DemoMode::WfmTone, 240000.0, false);
    REQUIRE(source.read(samples.data(), samples.size()) == static_cast<std::ptrdiff_t>(samples.size()));
    // The wanted FM carrier has constant amplitude 0.35; only bounded noise may vary it.
    for (const auto sample : samples) REQUIRE(std::abs(std::abs(sample) - 0.35f) < 0.0022f);

    DemoSource wide(DemoMode::WfmTone, 480000.0, false);
    REQUIRE(wide.read(samples.data(), samples.size()) == static_cast<std::ptrdiff_t>(samples.size()));
    REQUIRE(std::any_of(samples.begin(), samples.end(), [](cf32 sample) {
        return std::abs(std::abs(sample) - 0.35f) > 0.02f;
    }));
}

TEST_CASE("All demo transmitters translate with the receiver LO and do not repeat in other bands", "[demo][tuning]") {
    for (const auto mode : {DemoMode::NfmTone, DemoMode::AmTone, DemoMode::WfmTone, DemoMode::UsbTone,
                            DemoMode::LsbTone, DemoMode::CwTone, DemoMode::MultiSignal}) {
        CAPTURE(static_cast<int>(mode));
        const double rate = mode == DemoMode::WfmTone ? 480000.0 : 240000.0;
        DemoSource reference(mode, rate, false), tuned(mode, rate, false);
        std::vector<cf32> base(611), moved(611);
        double phase = 0;
        for (const double delta : {0.0, 12000.0, -12000.0, 0.0}) {
            REQUIRE(tuned.setCenterFrequency(kDemoReferenceHz + delta));
            REQUIRE(reference.read(base.data(), base.size()) == std::ssize(base));
            REQUIRE(tuned.read(moved.data(), moved.size()) == std::ssize(moved));
            double maxError = 0;
            for (std::size_t i = 0; i < base.size(); ++i) {
                const auto expected = std::complex<double>(base[i]) * std::polar(1.0, phase);
                maxError = std::max(maxError, std::abs(std::complex<double>(moved[i]) - expected));
                phase = std::remainder(phase - kTwoPi * delta / rate, kTwoPi);
            }
            REQUIRE(maxError < 0.0043); // receiver noise does not move with the stations
        }
        for (const double delta : {rate, -10 * rate}) {
            REQUIRE(tuned.setCenterFrequency(kDemoReferenceHz + delta));
            REQUIRE(reference.read(base.data(), base.size()) == std::ssize(base));
            REQUIRE(tuned.read(moved.data(), moved.size()) == std::ssize(moved));
            REQUIRE(std::all_of(moved.begin(), moved.end(), [](cf32 x) { return std::abs(x) < 0.0022f; }));
        }
        REQUIRE(tuned.setCenterFrequency(kDemoReferenceHz));
        REQUIRE(tuned.read(moved.data(), moved.size()) == std::ssize(moved));
        REQUIRE(std::any_of(moved.begin(), moved.end(), [](cf32 x) { return std::abs(x) > 0.04f; }));
        REQUIRE(reference.read(base.data(), base.size()) == std::ssize(base));
        // Both excursions are integer multiples of Fs and the earlier shifts
        // cancel, so the returned FM phase must match a continuously tuned RX.
        REQUIRE(std::equal(base.begin(), base.end(), moved.begin(), [](cf32 a, cf32 b) { return std::abs(a - b) < 1e-5f; }));
    }
}

TEST_CASE("Retuning across Nyquist keeps the in-band demo reference and drops its neighbor", "[demo][tuning]") {
    constexpr double rate = 240000.0;
    DemoSource source(DemoMode::AmTone, rate, false);
    REQUIRE(source.setCenterFrequency(kDemoReferenceHz + 140000));
    std::vector<cf32> iq(4800);
    REQUIRE(source.read(iq.data(), iq.size()) == std::ssize(iq));
    const auto amplitude = [&](double hz) {
        std::complex<double> sum{};
        for (std::size_t i = 0; i < iq.size(); ++i) sum += std::complex<double>(iq[i]) * std::polar(1.0, -kTwoPi * hz * i / rate);
        return std::abs(sum) / iq.size();
    };
    REQUIRE(amplitude(-115000) > 0.3);  // 100.025 MHz AM
    REQUIRE(amplitude(-45000) > 0.01);  // 100.095 MHz reference
    REQUIRE(amplitude(30000) < 0.001);  // 99.930 MHz would wrap here
}

TEST_CASE("Packed PCM24 multichannel WAV selects the I/Q pair and classifies untagged samples without moving playback", "[wav]") {
    TemporaryWav temp;
    constexpr unsigned rate = 48000, n = 10000, stride = 12;
    std::ofstream out(temp.path(), std::ios::binary);
    out.write("RIFF",4); put32(out,36+n*stride); out.write("WAVEfmt ",8); put32(out,16); put16(out,1); put16(out,4);
    put32(out,rate); put32(out,rate*stride); put16(out,stride); put16(out,24); out.write("data",4); put32(out,n*stride);
    auto component = [&](double x) { const auto v = static_cast<unsigned>(static_cast<int>(x * 8388608)); for (int b=0;b<3;++b) out.put(char(v>>(8*b))); };
    for (unsigned i=0;i<n;++i) {
        auto angle=kTwoPi*i/12.0; double re=.5*std::cos(angle), im=.5*std::sin(angle);
        component(re);component(re);component(im);component(re);
    }
    out.close();
    WavIqSource stereo(temp.path(),false,false), iq(temp.path(),false,false,1);
    REQUIRE(iq.isOpen()); REQUIRE(iq.channelPairs()==2);
    REQUIRE(stereo.mediaHint()==WavMediaHint::LikelyAudio); REQUIRE(iq.mediaHint()==WavMediaHint::LikelyIq);
    REQUIRE(iq.positionSeconds()==0); cf32 one; REQUIRE(iq.read(&one,1)==1); REQUIRE(one==cf32(0,.5f));
    REQUIRE_FALSE(WavIqSource(temp.path(),false,false,2).isOpen());
}

TEST_CASE("Extended raw format table decodes signed, unsigned and IEEE lanes in both byte orders", "[raw]") {
    for (const auto& f : iqSampleFormats) {
        CAPTURE(f.name);
        std::array<std::uint8_t,16> frame{};
        const unsigned bits=f.bytes*8;
        std::uint64_t plus=0,minus=0;
        if (f.kind==IqSampleFormat::Float) {
            plus = bits==32 ? std::bit_cast<std::uint32_t>(.5f) : std::bit_cast<std::uint64_t>(.5);
            minus = bits==32 ? std::bit_cast<std::uint32_t>(-.5f) : std::bit_cast<std::uint64_t>(-.5);
        } else {
            const auto quarter = std::uint64_t(1) << (bits-2);
            plus = f.kind==IqSampleFormat::Unsigned ? 3*quarter : quarter;
            minus = f.kind==IqSampleFormat::Unsigned ? quarter : 3*quarter;
        }
        for(unsigned b=0;b<f.bytes;++b) { const auto j=f.bigEndian ? f.bytes-1-b : b; frame[j]=std::uint8_t(plus>>(8*b)); frame[j+f.bytes]=std::uint8_t(minus>>(8*b)); }
        cf32 v; REQUIRE(f.decode(frame.data(),2*f.bytes,1,&v));
        REQUIRE(v.real()==Catch::Approx(.5).margin(.004)); REQUIRE(v.imag()==Catch::Approx(-.5).margin(.004));
    }
}
