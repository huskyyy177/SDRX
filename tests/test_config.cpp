#include "config/AppConfig.h"
#include "core/Types.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>

using namespace sdrx;

namespace {

std::filesystem::path testFile(const std::string& name) {
    return std::filesystem::temp_directory_path() / name;
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(output.good());
    output << text;
}

std::string readText(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("Receive buffer preferences survive a device switch and preserve explicit defaults", "[config][rx-buffers]") {
    const auto path = testFile("sdrx-config-receive-buffers.toml");
    writeText(path, "schema_version = 3\n[source.rx_buffers.invalid]\nmode = 'manual'\nsize = -1\n");
    auto config = AppConfig::load(path, nullptr);
    REQUIRE(config.source.rxBuffers.empty());
    config.source.rxBuffers = {{"rtlsdr/id/one", {RxBufferMode::Driver}},
                               {"rtlsdr/id/two", {RxBufferMode::Manual, 32768, 8}},
                               {"lime/args/driver=lime", {RxBufferMode::Automatic}}};
    REQUIRE(config.save(path, nullptr));
    CHECK(AppConfig::load(path, nullptr).source.rxBuffers == config.source.rxBuffers);
    std::filesystem::remove(path);
}

TEST_CASE("Unavailable recording routes in an old profile fall back to the primary VFO", "[config][recording]") {
    const auto path = testFile("sdrx-config-absent-recording-vfo.toml");
    for (const auto* route : {"B", "mix"}) {
        writeText(path, std::string("schema_version = 3\n[recording]\naudio_route = \"") + route + "\"\n");
        const auto config = AppConfig::load(path, nullptr);
        REQUIRE(config.recording.audio_route == "A");
        REQUIRE(config.save(path, nullptr));
        REQUIRE(AppConfig::load(path, nullptr).recording.audio_route == "A");
    }
    std::filesystem::remove(path);
}

TEST_CASE("Display preferences persist with optional fonts and an exact 10 dB range", "[config][display]") {
    const auto path = testFile("sdrx-config-display-preferences.toml");
    writeText(path, "schema_version = 2\n[display]\n");
    auto config = AppConfig::load(path, nullptr);
    REQUIRE(config.display.color_trace);
    REQUIRE(config.display.font_family.empty());
    config.display.color_trace = false;
    config.display.font_family = "微软雅黑";
    config.display.db_min = -190.0;
    config.display.db_max = -180.0;
    REQUIRE(config.save(path, nullptr));
    config = AppConfig::load(path, nullptr);
    REQUIRE_FALSE(config.display.color_trace);
    REQUIRE(config.display.font_family == "微软雅黑");
    REQUIRE(config.display.db_min == -190.0);
    REQUIRE(config.display.db_max == -180.0);

    config.display.font_family = std::string(257, 'x');
    REQUIRE(config.save(path, nullptr));
    REQUIRE(AppConfig::load(path, nullptr).display.font_family.empty());
    config.display.font_family = "Invalid\nFamily";
    REQUIRE(config.save(path, nullptr));
    REQUIRE(AppConfig::load(path, nullptr).display.font_family.empty());
    std::filesystem::remove(path);
}

TEST_CASE("Missing plugin preference inherits the legacy chain once", "[config][plugin]") {
    const auto path = testFile("sdrx-config-plugin-switch.toml");
    for (const bool agc : {false, true}) {
        writeText(path, std::string("schema_version = 3\n[audio]\nagc_enabled = ") + (agc ? "true" : "false"));
        auto config = AppConfig::load(path, nullptr);
        REQUIRE(config.audio.plugins_enabled == agc);
        config.audio.plugins_enabled = !agc;
        REQUIRE(config.save(path, nullptr));
        config = AppConfig::load(path, nullptr);
        REQUIRE(config.audio.agc_enabled == agc);
        REQUIRE(config.audio.plugins_enabled == !agc);
    }
    std::filesystem::remove(path);
}

TEST_CASE("Narrow and single-sideband channels round-trip to the sampled edge", "[config][tuning]") {
    const auto path = testFile("sdrx-config-passband-edge.toml");
    AppConfig config;
    config.source.sample_rate = 240000.0;
    config.demod.bandwidth_hz = 4000.0;
    struct Edge { const char* mode; double requested; double saved; };
    const Edge edges[] = {{"NFM", -120000, -117999}, {"NFM", 120000, 117999},
                          {"USB", -120000, -119999}, {"USB", 120000, 115999},
                          {"LSB", -120000, -115999}, {"LSB", 120000, 119999}};
    for (const auto& edge : edges) {
        config.demod.mode = edge.mode;
        config.demod.offset_hz = edge.requested;
        REQUIRE(config.save(path, nullptr));
        REQUIRE(AppConfig::load(path, nullptr).demod.offset_hz == edge.saved);
    }
    std::filesystem::remove(path);
}

TEST_CASE("Config migrates the old radio section", "[config]") {
    const std::filesystem::path path = testFile("sdrx-config-migration.toml");
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".v0.bak");

    writeText(path, R"(
schema_version = 0

[radio]
type = "demo"
demo_mode = "am"
center_frequency = 123000000.0
sample_rate = 48000.0

[demod]
mode = "AM"
offset_hz = 5000.0
bandwidth_hz = 8000.0

[display]
fft_size = 2048
window = "hann"
smoothing = 0.25
db_min = -110.0
db_max = -20.0
colormap = 2

[audio]
volume = 0.4
squelch_db = -80.0
deemphasis = false
)");

    std::string warning;
    const AppConfig config = AppConfig::load(path, &warning);

    REQUIRE(warning.empty());
    REQUIRE(config.schema_version == kConfigSchemaVersion);
    REQUIRE(config.source.type == "demo");
    REQUIRE(config.source.demo_mode == "am");
    REQUIRE(config.source.center_frequency == Catch::Approx(123000000.0));
    REQUIRE(config.source.sample_rate == Catch::Approx(48000.0));
    REQUIRE(config.demod.mode == "AM");
    REQUIRE(config.demod.offset_hz == Catch::Approx(5000.0));
    REQUIRE(config.demod.bandwidth_hz == Catch::Approx(8000.0));
    REQUIRE(config.display.fft_size == 2048);
    REQUIRE(config.display.window == "hann");
    REQUIRE(config.display.colormap == 2);
    REQUIRE(config.audio.volume == Catch::Approx(0.4));
    REQUIRE(config.audio.squelch_db == Catch::Approx(-80.0));
    REQUIRE_FALSE(config.audio.deemphasis);
    REQUIRE(std::filesystem::exists(path.string() + ".v0.bak"));

    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".v0.bak");
}

TEST_CASE("Config rejects a newer schema instead of overwriting it", "[config]") {
    const std::filesystem::path path = testFile("sdrx-config-future.toml");
    writeText(path, R"(
schema_version = 999

[source]
type = "demo"
center_frequency = 42000000.0
)");

    std::string warning;
    const AppConfig config = AppConfig::load(path, &warning);
    REQUIRE_FALSE(warning.empty());
    REQUIRE_FALSE(config.writable);
    REQUIRE(config.source.center_frequency == Catch::Approx(100000000.0));

    const std::string original = readText(path);
    std::string error;
    REQUIRE_FALSE(config.save(path, &error));
    REQUIRE_FALSE(error.empty());
    REQUIRE(readText(path) == original);

    std::filesystem::remove(path);
}

TEST_CASE("Config round-trips through TOML", "[config]") {
    const std::filesystem::path path = testFile("sdrx-config-roundtrip.toml");
    std::filesystem::remove(path);

    AppConfig original;
    original.source.type = "wav";
    original.source.wav_path = "D:/iq/sample.wav";
    original.source.file_loop = false;
    original.audio.filter_custom = true;
    original.audio.filter_highpass_hz = 220;
    original.audio.filter_lowpass_hz = 4500;
    original.display.waterfall_independent = true;
    original.display.waterfall_db_min = -108;
    original.display.waterfall_db_max = -55;
    original.source.center_frequency = 99.5e6;
    original.source.sample_rate = 250000.0;
    original.demod.mode = "AM";
    original.demod.offset_hz = 12000.0;
    original.demod.bandwidth_hz = 15000.0;
    original.display.fft_size = 8192;
    original.display.window = "hamming";
    original.display.smoothing = 0.3;
    original.display.db_min = -110.0;
    original.display.db_max = -20.0;
    original.display.colormap = 2;
    original.audio.volume = 0.55;
    original.audio.squelch_db = -70.0;
    original.audio.deemphasis = false;
    original.source.device_args = "driver=rtlsdr,serial=01234567";
    original.source.device_gain = 29.7;
    original.source.device_ppm = -1.5;
    original.source.hardware_agc = true;
    original.display.zoom = 4.0;
    original.display.view_offset_hz = 12500.0;
    original.display.split_fraction = 0.6;
    original.display.peak_hold = true;
    original.display.waterfall_rate = 24.0;
    original.audio.muted = true;
    original.audio.agc_enabled = true;
    original.recording_directory = "D:/录音/IQ";
    original.frequency_step = 12500.0;
    original.demo_index = 6;
    original.bookmarks = {{"航空AM", 118.1e6, "AM", 8000.0},
                          {"CW", 7.023e6, "CW", 500.0}};

    std::string error;
    REQUIRE(original.save(path, &error));
    REQUIRE(error.empty());

    std::string warning;
    const AppConfig loaded = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(loaded.source.type == "wav");
    REQUIRE(loaded.source.wav_path == "D:/iq/sample.wav");
    REQUIRE(loaded.source.center_frequency == Catch::Approx(99.5e6));
    REQUIRE(loaded.demod.mode == "AM");
    REQUIRE(loaded.demod.offset_hz == Catch::Approx(12000.0));
    REQUIRE(loaded.display.fft_size == 8192);
    REQUIRE(loaded.display.window == "hamming");
    REQUIRE(loaded.display.colormap == 2);
    REQUIRE(loaded.audio.volume == Catch::Approx(0.55));
    REQUIRE_FALSE(loaded.audio.deemphasis);
    REQUIRE(loaded.schema_version == kConfigSchemaVersion);
    REQUIRE(loaded.writable);
    REQUIRE(loaded.source.device_args == original.source.device_args);
    REQUIRE(loaded.source.device_gain == Catch::Approx(original.source.device_gain));
    REQUIRE(loaded.source.device_ppm == Catch::Approx(original.source.device_ppm));
    REQUIRE(loaded.source.hardware_agc);
    REQUIRE(loaded.display.zoom == Catch::Approx(4.0));
    REQUIRE(loaded.display.view_offset_hz == Catch::Approx(12500.0));
    REQUIRE(loaded.display.split_fraction == Catch::Approx(0.6));
    REQUIRE(loaded.display.peak_hold);
    REQUIRE(loaded.display.waterfall_rate == Catch::Approx(24.0));
    REQUIRE_FALSE(loaded.source.file_loop);
    REQUIRE(loaded.audio.filter_custom);
    REQUIRE(loaded.audio.filter_highpass_hz == 220);
    REQUIRE(loaded.audio.filter_lowpass_hz == 4500);
    REQUIRE(loaded.display.waterfall_independent);
    REQUIRE(loaded.display.waterfall_db_min == -108);
    REQUIRE(loaded.display.waterfall_db_max == -55);
    REQUIRE(loaded.audio.muted);
    REQUIRE(loaded.audio.agc_enabled);
    REQUIRE(loaded.recording_directory == original.recording_directory);
    REQUIRE(loaded.frequency_step == Catch::Approx(12500.0));
    REQUIRE(loaded.demo_index == 6);
    REQUIRE(loaded.bookmarks.size() == 2);
    REQUIRE(loaded.bookmarks[0].name == "航空AM");
    REQUIRE(loaded.bookmarks[0].frequency == Catch::Approx(118.1e6));
    REQUIRE(loaded.bookmarks[0].mode == "AM");
    REQUIRE(loaded.bookmarks[0].bandwidth == Catch::Approx(8000.0));
    REQUIRE(loaded.bookmarks[1].mode == "CW");
    REQUIRE(loaded.bookmarks[1].bandwidth == Catch::Approx(500.0));
    REQUIRE(readText(path).find("writable") == std::string::npos);

    // Saving again exercises replacement of an existing configuration file.
    AppConfig updated = loaded;
    updated.audio.volume = 0.25;
    REQUIRE(updated.save(path, &error));
    REQUIRE(AppConfig::load(path, &warning).audio.volume == Catch::Approx(0.25));

    std::filesystem::remove(path);
}

TEST_CASE("Config preserves malformed and invalid-version files", "[config]") {
    const auto path = testFile("sdrx-config-protected.toml");
    const std::string examples[] = {
        "schema_version = 2\n[source\ncenter_frequency = 42000000\n",
        "schema_version = -1\n",
        "schema_version = 'future'\n",
        "schema_version = 9223372036854775807\n"
    };
    for (const auto& original : examples) {
        writeText(path, original);
        std::string warning;
        auto config = AppConfig::load(path, &warning);
        REQUIRE_FALSE(warning.empty());
        REQUIRE_FALSE(config.writable);
        config.audio.volume = 0.1;
        std::string error;
        REQUIRE_FALSE(config.save(path, &error));
        REQUIRE_FALSE(error.empty());
        REQUIRE(readText(path) == original);
    }
    std::filesystem::remove(path);
}

TEST_CASE("Config migrates version one with exact backup and extension settings", "[config]") {
    const auto path = testFile("sdrx-config-v1.toml");
    const auto backup = std::filesystem::path(path.string() + ".v1.bak");
    std::filesystem::remove(backup);
    const std::string original = R"(# Original comments survive in the backup.
schema_version = 1
custom_root_setting = 'keep me'

[source]
type = "wav"
wav_path = "D:/IQ/recording.wav"
sample_rate = 192000.0
center_frequency = 144390000.0
custom_driver_setting = 17

[demod]
mode = "AM"
offset_hz = -12500.0
bandwidth_hz = 9000.0

[extension]
enabled = true
)";
    writeText(path, original);
    std::string warning;
    const auto migrated = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(migrated.writable);
    REQUIRE(migrated.schema_version == kConfigSchemaVersion);
    REQUIRE(migrated.source.center_frequency == Catch::Approx(144390000.0));
    REQUIRE(migrated.source.sample_rate == Catch::Approx(192000.0));
    REQUIRE(migrated.demod.offset_hz == Catch::Approx(-12500.0));
    REQUIRE(migrated.demod.mode == "AM");
    REQUIRE(migrated.demod.bandwidth_hz == Catch::Approx(9000.0));
    REQUIRE(readText(backup) == original);
    REQUIRE(readText(path) == original);
    std::string error;
    REQUIRE(migrated.save(path, &error));
    const auto saved = readText(path);
    REQUIRE(saved.find("custom_root_setting") != std::string::npos);
    REQUIRE(saved.find("custom_driver_setting") != std::string::npos);
    REQUIRE(saved.find("[extension]") != std::string::npos);
    REQUIRE(readText(backup) == original);
    std::filesystem::remove(path);
    std::filesystem::remove(backup);
}

TEST_CASE("Config retains hardware source and all supported modes", "[config]") {
    const auto path = testFile("sdrx-config-modes.toml");
    for (const std::string mode : {"NFM", "AM", "WFM", "USB", "LSB", "CW", "DSB", "RAW"}) {
        AppConfig config;
        config.source.type = "soapy";
        config.source.demo_mode = "multisignal";
        config.demod.mode = mode;
        config.demod.bandwidth_hz = mode == "CW" ? 500.0 : 12500.0;
        std::string error;
        REQUIRE(config.save(path, &error));
        std::string warning;
        const auto loaded = AppConfig::load(path, &warning);
        REQUIRE(warning.empty());
        REQUIRE(loaded.source.type == "soapy");
        REQUIRE(loaded.source.demo_mode == "multisignal");
        REQUIRE(loaded.demod.mode == mode);
        REQUIRE(loaded.demod.bandwidth_hz == Catch::Approx(config.demod.bandwidth_hz));
    }
    std::filesystem::remove(path);
}

TEST_CASE("RFSPACE and AOR retain independent converter settings", "[config][source]") {
    const auto path = testFile("sdrx-config-converters.toml");
    writeText(path, "schema_version = 2\n[source.rfspace]\nport = 50000\n[source.aor_iq]\nserial_port = 3\n");
    auto config = AppConfig::load(path, nullptr);
    REQUIRE(config.source.rfspace.frequencyShiftHz == 0);
    REQUIRE(config.source.aorIq.frequencyShiftHz == 0);
    config.source.rfspace.frequencyShiftHz = 125000000;
    config.source.aorIq.frequencyShiftHz = -10000000;
    config.source.centers["rfspace"] = 150e6;
    config.source.centers["aor_iq"] = 7.2e6;
    REQUIRE(config.save(path, nullptr));
    const auto restored = AppConfig::load(path, nullptr);
    REQUIRE(restored.source.rfspace.frequencyShiftHz == 125000000);
    REQUIRE(restored.source.aorIq.frequencyShiftHz == -10000000);
    REQUIRE(restored.source.centers.at("rfspace") == 150e6);
    REQUIRE(restored.source.centers.at("aor_iq") == 7.2e6);
    std::filesystem::remove(path);
}

TEST_CASE("Radio controls preserve disabled values and RAW selections across reload", "[config][settings]") {
    const auto path = testFile("sdrx-config-radio-controls.toml");
    std::string warning, error;
    writeText(path, "schema_version = 2\n[source]\ncustom_driver_setting = 17\n");
    auto config = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    // Older files keep the former RF gate and do not turn on device features.
    REQUIRE(config.audio.squelch_enabled);
    REQUIRE(config.demod.cw_shift_hz == Catch::Approx(700.0));
    REQUIRE_FALSE(config.demod.anti_fading);
    REQUIRE_FALSE(config.demod.lock_carrier);
    REQUIRE_FALSE(config.demod.sticky_lock);
    REQUIRE(config.source.direct_sampling == 0);
    REQUIRE_FALSE(config.source.rtl_agc);
    REQUIRE_FALSE(config.source.offset_tuning);
    REQUIRE_FALSE(config.source.bias_tee);
    REQUIRE_FALSE(config.source.frequency_shift_enabled);
    REQUIRE_FALSE(config.source.iq_correction);
    REQUIRE_FALSE(config.source.invert_spectrum);

    config.source.type = "soapy";
    config.source.sample_rate = 2400000.0;
    config.source.direct_sampling = 2;
    config.source.rtl_agc = true;
    config.source.offset_tuning = true;
    config.source.bias_tee = true;
    config.source.frequency_shift_enabled = true;
    config.source.frequency_shift_hz = -125000000.0;
    config.source.iq_correction = true;
    config.source.invert_spectrum = true;
    config.demod.mode = "raw";
    config.demod.bandwidth_hz = 2000000.0;
    config.demod.cw_shift_hz = 1200.0;
    config.demod.anti_fading = true;
    config.demod.lock_carrier = true;
    config.demod.sticky_lock = true;
    config.audio.squelch_db = -77.0;
    config.audio.squelch_enabled = false;
    config.secondary.mode = "raw";
    config.secondary.bandwidth_hz = 2100000.0;
    config.bookmarks = {{"Raw capture", 100.0e6, "raw", 2000000.0}};
    REQUIRE(config.save(path, &error));
    auto loaded = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(loaded.source.direct_sampling == 2);
    REQUIRE(loaded.source.rtl_agc);
    REQUIRE(loaded.source.offset_tuning);
    REQUIRE(loaded.source.bias_tee);
    REQUIRE(loaded.source.frequency_shift_enabled);
    REQUIRE(loaded.source.frequency_shift_hz == Catch::Approx(-125000000.0));
    REQUIRE(loaded.source.iq_correction);
    REQUIRE(loaded.source.invert_spectrum);
    REQUIRE(loaded.demod.mode == "RAW");
    REQUIRE(loaded.demod.bandwidth_hz == Catch::Approx(1920000.0));
    REQUIRE(loaded.demod.cw_shift_hz == Catch::Approx(1200.0));
    REQUIRE(loaded.demod.anti_fading);
    REQUIRE(loaded.demod.lock_carrier);
    REQUIRE(loaded.demod.sticky_lock);
    REQUIRE_FALSE(loaded.audio.squelch_enabled);
    REQUIRE(loaded.audio.squelch_db == Catch::Approx(-77.0));
    REQUIRE(loaded.secondary.mode == "RAW");
    REQUIRE(loaded.secondary.bandwidth_hz == Catch::Approx(1920000.0));
    REQUIRE(loaded.bookmarks.front().mode == "RAW");
    REQUIRE(loaded.bookmarks.front().bandwidth == Catch::Approx(2000000.0));
    REQUIRE(readText(path).find("custom_driver_setting = 17") != std::string::npos);

    // Turning off the converter preserves its offset for the next use.
    loaded.source.frequency_shift_enabled = false;
    REQUIRE(loaded.save(path, &error));
    loaded = AppConfig::load(path, &warning);
    REQUIRE_FALSE(loaded.source.frequency_shift_enabled);
    REQUIRE(loaded.source.frequency_shift_hz == Catch::Approx(-125000000.0));
    std::filesystem::remove(path);
}

TEST_CASE("Radio control bounds match the usable IQ bandwidth and sanitize invalid values", "[config][settings]") {
    const auto path = testFile("sdrx-config-radio-control-bounds.toml");
    std::string warning, error;
    writeText(path, R"(
schema_version = 2
[source]
sample_rate = 2400000
direct_sampling = 99
frequency_shift_hz = 1e300
[demod]
bandwidth_hz = 1e300
cw_shift_hz = -1e300
[secondary]
bandwidth_hz = 1e300
)");
    auto config = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(config.source.direct_sampling == 2);
    REQUIRE(config.source.frequency_shift_hz == Catch::Approx(9999999999.0));
    REQUIRE(config.demod.cw_shift_hz == Catch::Approx(100.0));
    REQUIRE(config.demod.bandwidth_hz == Catch::Approx(1920000.0));
    REQUIRE(config.secondary.bandwidth_hz == Catch::Approx(1920000.0));

    config.source.direct_sampling = -1;
    config.source.frequency_shift_hz = std::numeric_limits<double>::quiet_NaN();
    config.demod.cw_shift_hz = std::numeric_limits<double>::infinity();
    REQUIRE(config.save(path, &error));
    config = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(config.source.direct_sampling == 0);
    REQUIRE(config.source.frequency_shift_hz == Catch::Approx(0.0));
    REQUIRE(config.demod.cw_shift_hz == Catch::Approx(700.0));
    REQUIRE(readText(path).find("= nan") == std::string::npos);
    REQUIRE(readText(path).find("= inf") == std::string::npos);
    std::filesystem::remove(path);
}

TEST_CASE("Config preserves wideband hardware rates and remote selectors", "[config]") {
    const auto path = testFile("sdrx-config-wideband-hardware.toml");
    for (double rate : {6000000.0, 10000000.0, 30720000.0, 61440000.0, kMaxSourceSampleRate}) {
        AppConfig config;
        config.source.type = "soapy";
        config.source.sample_rate = rate;
        config.source.device_args = "driver=remote,remote=192.0.2.1:55132,remote:driver=lime";
        config.source.device_ppm = -1000.0;
        config.source.device_gain = -20.0;
        config.bookmarks = {{"Wideband", 100.0e6, "WFM", rate * 0.8}};
        std::string error;
        REQUIRE(config.save(path, &error));
        REQUIRE(error.empty());
        std::string warning;
        const auto loaded = AppConfig::load(path, &warning);
        REQUIRE(warning.empty());
        REQUIRE(loaded.source.sample_rate == Catch::Approx(rate));
        REQUIRE(loaded.source.device_args == config.source.device_args);
        REQUIRE(loaded.source.device_ppm == Catch::Approx(-1000.0));
        REQUIRE(loaded.source.device_gain == Catch::Approx(-20.0));
        REQUIRE(loaded.bookmarks.size() == 1);
        REQUIRE(loaded.bookmarks.front().bandwidth == Catch::Approx(rate * 0.8));
    }
    AppConfig excessive;
    excessive.source.sample_rate = kMaxSourceSampleRate + 1.0;
    std::string error, warning;
    REQUIRE(excessive.save(path, &error));
    REQUIRE(AppConfig::load(path, &warning).source.sample_rate == Catch::Approx(240000.0));
    std::filesystem::remove(path);
}

TEST_CASE("Config sanitizes non-finite and huge TOML numeric values", "[config]") {
    const auto path = testFile("sdrx-config-finite.toml");
    writeText(path, R"(
schema_version = 2
frequency_step = nan
demo_index = 1e300

[source]
sample_rate = inf
center_frequency = -inf
device_gain = nan
device_ppm = inf

[demod]
offset_hz = nan
bandwidth_hz = inf

[display]
fft_size = 1e300
colormap = -1e300
window = "invalid"
smoothing = nan
db_min = -inf
db_max = inf
zoom = nan
view_offset_hz = inf
split_fraction = -1e300
waterfall_rate = inf

[audio]
volume = nan
squelch_db = -inf

[[bookmarks]]
name = "invalid"
frequency = nan

[[bookmarks]]
name = "valid"
frequency = 7023000.0
mode = "cw"
bandwidth = nan
)");
    std::string warning;
    const auto config = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(config.writable);
    REQUIRE(config.source.sample_rate == Catch::Approx(240000.0));
    REQUIRE(config.source.center_frequency == Catch::Approx(100.0e6));
    REQUIRE(std::isfinite(config.source.device_gain));
    REQUIRE(std::isfinite(config.source.device_ppm));
    REQUIRE(std::isfinite(config.demod.offset_hz));
    REQUIRE(std::isfinite(config.demod.bandwidth_hz));
    REQUIRE(config.display.fft_size == kMaxFftSize);
    REQUIRE(config.display.colormap == 0);
    REQUIRE(config.display.window == "blackman-harris");
    REQUIRE(std::isfinite(config.display.smoothing));
    REQUIRE(std::isfinite(config.display.db_min));
    REQUIRE(std::isfinite(config.display.db_max));
    REQUIRE(config.display.db_max > config.display.db_min + 10.0);
    REQUIRE(config.display.zoom == 0.0);
    REQUIRE(std::isfinite(config.display.view_offset_hz));
    REQUIRE(config.display.split_fraction >= 0.15);
    REQUIRE(std::isfinite(config.display.waterfall_rate));
    REQUIRE(std::isfinite(config.audio.volume));
    REQUIRE(std::isfinite(config.audio.squelch_db));
    REQUIRE(std::isfinite(config.frequency_step));
    REQUIRE(config.demo_index == 6);
    REQUIRE(config.bookmarks.size() == 1);
    REQUIRE(config.bookmarks[0].mode == "CW");
    REQUIRE(std::isfinite(config.bookmarks[0].bandwidth));
    std::string error;
    REQUIRE(config.save(path, &error));
    REQUIRE(readText(path).find("= nan") == std::string::npos);
    REQUIRE(readText(path).find("= inf") == std::string::npos);
    std::filesystem::remove(path);
}

TEST_CASE("Config sanitizes non-finite values supplied by application code", "[config]") {
    const auto path = testFile("sdrx-config-finite-save.toml");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    AppConfig config;
    config.source.sample_rate = infinity;
    config.source.center_frequency = nan;
    config.source.device_gain = nan;
    config.source.device_ppm = infinity;
    config.demod.offset_hz = nan;
    config.demod.bandwidth_hz = infinity;
    config.display.smoothing = nan;
    config.display.zoom = infinity;
    config.display.view_offset_hz = nan;
    config.display.split_fraction = nan;
    config.display.waterfall_rate = infinity;
    config.display.db_min = nan;
    config.display.db_max = infinity;
    config.audio.volume = nan;
    config.audio.squelch_db = nan;
    config.frequency_step = nan;
    config.bookmarks = {{"bad", nan, "CW", 500.0}, {"good", 7.023e6, "CW", infinity}};
    std::string error;
    REQUIRE(config.save(path, &error));
    const auto contents = readText(path);
    REQUIRE(contents.find("= nan") == std::string::npos);
    REQUIRE(contents.find("= inf") == std::string::npos);
    std::string warning;
    const auto loaded = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(loaded.bookmarks.size() == 1);
    REQUIRE(loaded.bookmarks[0].name == "good");
    REQUIRE(std::isfinite(loaded.bookmarks[0].bandwidth));
    std::filesystem::remove(path);
}

TEST_CASE("Unnegotiated IQ sources retain sub-unity zoom and overview pan across save", "[config]") {
    const auto path = testFile("sdrx-config-pending-zoom.toml");
    for (const auto* source : {"spyserver", "aor_iq"}) {
        AppConfig config;
        config.source.type = source;
        config.display.zoom = 0.04;
        config.display.view_offset_hz = -850000;
        REQUIRE(config.save(path, nullptr));
        const auto read = AppConfig::load(path, nullptr);
        CHECK(read.display.zoom == Catch::Approx(0.04));
        CHECK(read.display.view_offset_hz == Catch::Approx(-850000));
    }
    std::filesystem::remove(path);
}

TEST_CASE("Failed config replacement preserves the destination", "[config]") {
    const auto directory = testFile("sdrx-config-save-target");
    const auto original = directory / "original.txt";
    std::filesystem::create_directory(directory);
    writeText(original, "must survive failed save");
    AppConfig config;
    std::string error;
    REQUIRE_FALSE(config.save(directory, &error));
    REQUIRE_FALSE(error.empty());
    REQUIRE(std::filesystem::is_directory(directory));
    REQUIRE(readText(original) == "must survive failed save");
    std::filesystem::remove(original);
    std::filesystem::remove(directory);
}

TEST_CASE("Receiver settings round-trip independently and preserve extension fields", "[config][settings]") {
    const auto path = testFile("sdrx-config-settings.toml");
    writeText(path, R"(
schema_version = 2
[recording]
extension_setting = "keep recorder extension"
[secondary]
extension_setting = 27
[audio]
extension_setting = true
)");
    std::string warning, error;
    auto config = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    config.source.type = "raw";
    config.source.wav_path = "D:/IQ/raw-signal.iq";
    config.source.demo_free_tuning = false;
    config.source.raw_sample_rate = 30720000.0;
    config.source.raw_center_frequency = 145500000.0;
    config.source.raw_format = "ci16_le";
    config.display.ui_scale = 1.25;
    config.display.show_band_plan = false;
    config.display.power_offset_db = -26.75;
    config.display.calibrated_power = true;
    config.audio.wfm_stereo = false;
    config.audio.rds_enabled = true;
    config.audio.deemphasis_us = 50.0;
    config.audio.noise_blanker = true;
    config.audio.noise_blanker_threshold = 12.0;
    config.audio.noise_reduction = true;
    config.audio.noise_reduction_strength = 0.75;
    config.audio.notch_enabled = true;
    config.audio.notch_hz = 1375.0;
    config.audio.notch_width_hz = 80.0;
    config.recording.segment_mb = 1024;
    config.recording.write_metadata = false;
    config.secondary.enabled = true;
    config.secondary.frequency = 145550000.0;
    config.secondary.mode = "usb";
    config.secondary.bandwidth_hz = 2700.0;
    config.secondary.volume = 0.35;
    REQUIRE(config.save(path, &error));
    REQUIRE(error.empty());
    const auto loaded = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(loaded.schema_version == kConfigSchemaVersion);
    REQUIRE(loaded.source.type == "raw");
    REQUIRE(loaded.source.file_type == "raw");
    REQUIRE(loaded.source.wav_path == config.source.wav_path);
    REQUIRE_FALSE(loaded.source.demo_free_tuning);
    REQUIRE(loaded.source.raw_sample_rate == Catch::Approx(30720000.0));
    REQUIRE(loaded.source.raw_center_frequency == Catch::Approx(145500000.0));
    REQUIRE(loaded.source.raw_format == "ci16_le");
    REQUIRE(loaded.display.ui_scale == Catch::Approx(1.25));
    REQUIRE_FALSE(loaded.display.show_band_plan);
    REQUIRE(loaded.display.power_offset_db == Catch::Approx(-26.75));
    REQUIRE(loaded.display.calibrated_power);
    REQUIRE_FALSE(loaded.audio.wfm_stereo);
    REQUIRE(loaded.audio.rds_enabled);
    REQUIRE(loaded.audio.deemphasis_us == Catch::Approx(50.0));
    REQUIRE(loaded.audio.noise_blanker);
    REQUIRE(loaded.audio.noise_blanker_threshold == Catch::Approx(12.0));
    REQUIRE(loaded.audio.noise_reduction);
    REQUIRE(loaded.audio.noise_reduction_strength == Catch::Approx(0.75));
    REQUIRE(loaded.audio.notch_enabled);
    REQUIRE(loaded.audio.notch_hz == Catch::Approx(1375.0));
    REQUIRE(loaded.audio.notch_width_hz == Catch::Approx(80.0));
    REQUIRE(loaded.recording.segment_mb == 1024);
    REQUIRE_FALSE(loaded.recording.write_metadata);
    REQUIRE(loaded.secondary.enabled);
    REQUIRE(loaded.secondary.frequency == Catch::Approx(145550000.0));
    REQUIRE(loaded.secondary.mode == "USB");
    REQUIRE(loaded.secondary.bandwidth_hz == Catch::Approx(2700.0));
    REQUIRE(loaded.secondary.volume == Catch::Approx(0.35));
    const auto saved = readText(path);
    REQUIRE(saved.find("keep recorder extension") != std::string::npos);
    REQUIRE(saved.find("extension_setting = 27") != std::string::npos);
    REQUIRE(saved.find("extension_setting = true") != std::string::npos);
    std::filesystem::remove(path);
}

TEST_CASE("Last file format survives source switching and older configurations", "[config][settings]") {
    const auto path = testFile("sdrx-config-file-type.toml");
    std::string warning, error;
    for (const std::string type : {"wav", "raw", "sigmf"}) {
        writeText(path, "schema_version = 2\n[source]\ntype = \"" + type + "\"\n");
        auto config = AppConfig::load(path, &warning);
        REQUIRE(warning.empty());
        REQUIRE(config.source.file_type == type);
        config.source.type = "demo";
        REQUIRE(config.save(path, &error));
        auto loaded = AppConfig::load(path, &warning);
        REQUIRE(loaded.source.type == "demo");
        REQUIRE(loaded.source.file_type == type);
        loaded.source.type = "soapy";
        REQUIRE(loaded.save(path, &error));
        REQUIRE(AppConfig::load(path, &warning).source.file_type == type);
    }
    writeText(path, "schema_version = 2\n[source]\ntype = \"demo\"\nfile_type = \"invalid\"\n");
    REQUIRE(AppConfig::load(path, &warning).source.file_type == "wav");
    writeText(path, "schema_version = 2\n[source]\ntype = \"raw\"\nfile_type = \"sigmf\"\n");
    REQUIRE(AppConfig::load(path, &warning).source.file_type == "raw");
    std::filesystem::remove(path);
}

TEST_CASE("Receiver settings reject malformed extremes without losing source identity", "[config][settings]") {
    const auto path = testFile("sdrx-config-settings-boundaries.toml");
    writeText(path, R"(
schema_version = 2
[source]
type = "sigmf"
sample_rate = 48000
raw_sample_rate = 1e300
raw_center_frequency = -5
raw_format = "unknown"
[display]
ui_scale = -1e300
power_offset_db = 1e300
[audio]
deemphasis_us = 60
noise_blanker_threshold = -10
noise_reduction_strength = 1e300
notch_hz = -1e300
notch_width_hz = 1e300
[recording]
segment_mb = 1e300
[secondary]
frequency = -100
mode = "invalid"
bandwidth_hz = 1e300
volume = -1e300
)");
    std::string warning, error;
    const auto config = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(config.writable);
    REQUIRE(config.source.type == "sigmf");
    REQUIRE(config.source.raw_sample_rate == Catch::Approx(240000.0));
    REQUIRE(config.source.raw_center_frequency == Catch::Approx(100.0e6));
    REQUIRE(config.source.raw_format == "cf32_le");
    REQUIRE(config.display.ui_scale == Catch::Approx(1.0));
    REQUIRE(config.display.power_offset_db == Catch::Approx(150.0));
    REQUIRE(config.audio.deemphasis_us == Catch::Approx(75.0));
    REQUIRE(config.audio.noise_blanker_threshold == Catch::Approx(2.0));
    REQUIRE(config.audio.noise_reduction_strength == Catch::Approx(1.0));
    REQUIRE(config.audio.notch_hz == Catch::Approx(50.0));
    REQUIRE(config.audio.notch_width_hz == Catch::Approx(2000.0));
    REQUIRE(config.recording.segment_mb == 16384);
    REQUIRE(config.secondary.frequency == Catch::Approx(100050000.0));
    REQUIRE(config.secondary.mode == "NFM");
    REQUIRE(config.secondary.bandwidth_hz == Catch::Approx(38400.0));
    REQUIRE(config.secondary.volume == Catch::Approx(0.0));
    REQUIRE(config.save(path, &error));
    REQUIRE(AppConfig::load(path, &warning).source.type == "sigmf");
    std::filesystem::remove(path);
}

TEST_CASE("Receiver settings sanitize application NaN values and retain safe defaults", "[config][settings]") {
    const auto path = testFile("sdrx-config-settings-nan.toml");
    AppConfig config;
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    config.source.raw_sample_rate = nan;
    config.source.raw_center_frequency = nan;
    config.display.ui_scale = nan;
    config.display.power_offset_db = nan;
    config.audio.deemphasis_us = nan;
    config.audio.noise_blanker_threshold = nan;
    config.audio.noise_reduction_strength = nan;
    config.audio.notch_hz = nan;
    config.audio.notch_width_hz = nan;
    config.recording.segment_mb = -10;
    config.secondary.frequency = nan;
    config.secondary.bandwidth_hz = nan;
    config.secondary.volume = nan;
    std::string warning, error;
    REQUIRE(config.save(path, &error));
    const auto loaded = AppConfig::load(path, &warning);
    REQUIRE(warning.empty());
    REQUIRE(loaded.source.raw_sample_rate == Catch::Approx(240000.0));
    REQUIRE(loaded.source.raw_center_frequency == Catch::Approx(100.0e6));
    REQUIRE(loaded.display.ui_scale == Catch::Approx(1.0));
    REQUIRE(loaded.display.power_offset_db == Catch::Approx(0.0));
    REQUIRE(loaded.audio.deemphasis_us == Catch::Approx(75.0));
    REQUIRE(loaded.audio.noise_blanker_threshold == Catch::Approx(8.0));
    REQUIRE(loaded.audio.noise_reduction_strength == Catch::Approx(0.5));
    REQUIRE(loaded.audio.notch_hz == Catch::Approx(1000.0));
    REQUIRE(loaded.audio.notch_width_hz == Catch::Approx(100.0));
    REQUIRE(loaded.recording.segment_mb == 0);
    REQUIRE(loaded.secondary.frequency == Catch::Approx(100050000.0));
    REQUIRE(loaded.secondary.bandwidth_hz == Catch::Approx(12500.0));
    REQUIRE(loaded.secondary.volume == Catch::Approx(0.5));
    REQUIRE(readText(path).find("= nan") == std::string::npos);
    REQUIRE(loaded.source.demo_free_tuning);
    REQUIRE(loaded.display.show_band_plan);
    REQUIRE_FALSE(loaded.display.calibrated_power);
    REQUIRE(loaded.audio.wfm_stereo);
    REQUIRE_FALSE(loaded.audio.rds_enabled);
    REQUIRE(loaded.recording.write_metadata);
    REQUIRE_FALSE(loaded.secondary.enabled);
    std::filesystem::remove(path);
}

TEST_CASE("Legacy themes migrate and new appearance persists independently of the plot palettes", "[config][display]") {
    const auto path = testFile("sdrx-theme-migration.toml");
    writeText(path, "schema_version = 2\n[display]\ntheme = 1\nspectrum_colormap = 3\ncolormap = 2\n");
    auto legacy = AppConfig::load(path, nullptr);
    REQUIRE(legacy.display.theme == 0);
    REQUIRE(legacy.display.accent_color == "#91c4ff");
    REQUIRE(legacy.display.spectrum_colormap == 3);
    REQUIRE(legacy.display.colormap == 2);
    writeText(path, "schema_version = 2\n[display]\ntheme = 2\n");
    auto config = AppConfig::load(path, nullptr);
    REQUIRE(config.display.theme == 1);
    config.display.accent_color = "#a144b6";
    config.display.fft_size = kMaxFftSize;
    REQUIRE(config.save(path, nullptr));
    config = AppConfig::load(path, nullptr);
    REQUIRE(config.display.theme == 1);
    REQUIRE(config.display.accent_color == "#a144b6");
    REQUIRE(config.display.fft_size == kMaxFftSize);
    std::filesystem::remove(path);
}

TEST_CASE("RFSPACE file settings enforce the NetSDR sample rate and width limits", "[config]") {
    const auto path = testFile("sdrx-rfspace-width.toml");
    writeText(path, "[source.rfspace]\nsample_rate = 3000000\nbits = 24\n");
    auto config = AppConfig::load(path, nullptr);
    REQUIRE(config.source.rfspace.sampleRate == kRfspaceMaxRate16);
    REQUIRE(config.source.rfspace.bits == 16);
    REQUIRE(validRfspaceFormat(kRfspaceMinRate, 16));
    REQUIRE(validRfspaceFormat(kRfspaceMinRate, 24));
    REQUIRE(validRfspaceFormat(kRfspaceMaxRate24, 24));
    REQUIRE_FALSE(validRfspaceFormat(kRfspaceMinRate - 1, 16));
    REQUIRE_FALSE(validRfspaceFormat(kRfspaceMaxRate24 + 1, 24));
    REQUIRE_FALSE(validRfspaceFormat(kRfspaceMaxRate16 + 1, 16));
    std::filesystem::remove(path);
}

TEST_CASE("Display refresh limits default to unlimited and migrate the old default pair", "[config][display]") {
    const auto path = testFile("sdrx-display-refresh.toml");
    auto backup = path;
    backup += ".v2.bak";
    std::filesystem::remove(backup);
    REQUIRE(AppConfig{}.display.spectrum_rate == 0.0);
    REQUIRE(AppConfig{}.display.waterfall_rate == 0.0);

    const std::string oldDefaults = "schema_version = 2\n[display]\nspectrum_rate = 30\nwaterfall_rate = 30\n";
    writeText(path, oldDefaults);
    auto config = AppConfig::load(path, nullptr);
    REQUIRE(config.writable);
    REQUIRE(config.display.spectrum_rate == 0.0);
    REQUIRE(config.display.waterfall_rate == 0.0);
    REQUIRE(readText(backup) == oldDefaults);
    REQUIRE(config.save(path, nullptr));
    REQUIRE(AppConfig::load(path, nullptr).display.spectrum_rate == 0.0);
    REQUIRE(AppConfig::load(path, nullptr).display.waterfall_rate == 0.0);

    writeText(path, "schema_version = 2\n[display]\nspectrum_rate = 30\nwaterfall_rate = 45\n");
    config = AppConfig::load(path, nullptr);
    REQUIRE(config.display.spectrum_rate == 30.0);
    REQUIRE(config.display.waterfall_rate == 45.0);

    config.display.spectrum_rate = kMaxDisplayRefreshRate;
    config.display.waterfall_rate = 0.0;
    REQUIRE(config.save(path, nullptr));
    config = AppConfig::load(path, nullptr);
    REQUIRE(config.display.spectrum_rate == kMaxDisplayRefreshRate);
    REQUIRE(config.display.waterfall_rate == 0.0);
    config.display.spectrum_rate = config.display.waterfall_rate = 30.0;
    REQUIRE(config.save(path, nullptr));
    config = AppConfig::load(path, nullptr);
    REQUIRE(config.display.spectrum_rate == 30.0);
    REQUIRE(config.display.waterfall_rate == 30.0);
    std::filesystem::remove(path);
    std::filesystem::remove(backup);
}

TEST_CASE("Overlap and per-VFO IF banks round trip with old profile defaults", "[config][signal-tools]") {
    const auto path = testFile("sdrx-if-bank-roundtrip.toml");
    writeText(path, "schema_version = 3\n[display]\nfft_size = 65536\n");
    auto config = AppConfig::load(path, nullptr);
    REQUIRE(config.display.fft_overlap_percent == 0);
    REQUIRE_FALSE(config.ifSettings[0].enabled());
    config.display.fft_overlap_percent = 87.5;
    auto& b = config.ifSettings[1];
    b.notchEnabled = true; b.notches[0] = {-1500, 137, 80}; b.notchCount = 1;
    b.nrEnabled = b.amAuto = true; b.amCarrierHz = 233; b.nrThresholdDb = -72;
    config.integrationSeconds = 3; config.snrIntervalSeconds = 0.25;
    REQUIRE(config.save(path, nullptr));
    auto saved = AppConfig::load(path, nullptr);
    REQUIRE(saved.ifSettings == config.ifSettings);
    REQUIRE(saved.display.fft_overlap_percent == 87.5);
    REQUIRE(saved.integrationSeconds == 3);
    REQUIRE(saved.snrIntervalSeconds == 0.25);
    saved.display.fft_overlap_percent = 101;
    REQUIRE(saved.save(path, nullptr));
    REQUIRE(AppConfig::load(path, nullptr).display.fft_overlap_percent == kMaxFftOverlapPercent);
    std::filesystem::remove(path);
}

TEST_CASE("Configuration refuses stale same-size writes and competing first saves","[config][revision]") {
    const auto path=testFile("sdrx-profile-concurrency.toml");
    std::filesystem::remove(path);
    auto a=AppConfig::load(path,nullptr),b=AppConfig::load(path,nullptr);
    bool conflict=false;
    a.display.split_fraction=.15;
    REQUIRE(a.save(path,nullptr,&conflict)); REQUIRE_FALSE(conflict);
    REQUIRE_FALSE(b.save(path,nullptr,&conflict)); REQUIRE(conflict);
    auto c=AppConfig::load(path,nullptr);
    CHECK(c.display.split_fraction==.15);
    const auto originalSize=std::filesystem::file_size(path);
    const auto stamp=std::filesystem::last_write_time(path);
    a.display.split_fraction=.85;
    REQUIRE(a.save(path,nullptr));
    REQUIRE(std::filesystem::file_size(path)==originalSize);
    std::filesystem::last_write_time(path,stamp);
    REQUIRE_FALSE(c.save(path,nullptr,&conflict)); REQUIRE(conflict);
    REQUIRE(AppConfig::load(path,nullptr).display.split_fraction==.85);
    std::filesystem::remove(path);
    REQUIRE_FALSE(a.save(path,nullptr,&conflict)); CHECK(conflict);
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("Custom demodulator bandwidth and split use the same persisted bounds","[config][limits]") {
    const auto path=testFile("sdrx-settings-bounds.toml");
    for (const auto width:{99,100,101,1500}) for (const auto split:{.14,.15,.2,.8,.85,.86}) {
        writeText(path,"[demod]\nmode='X-AM'\nbandwidth_hz="+std::to_string(width)+
                  "\n[display]\nsplit_fraction="+std::to_string(split)+"\n");
        auto c=AppConfig::load(path,nullptr);
        CHECK(c.demod.mode=="X-AM");
        CHECK(c.demod.bandwidth_hz==std::max(100,width));
        CHECK(c.display.split_fraction==std::clamp(split,.15,.85));
        REQUIRE(c.save(path,nullptr));
        auto saved=AppConfig::load(path,nullptr);
        CHECK(saved.demod.bandwidth_hz==c.demod.bandwidth_hz);
        CHECK(saved.display.split_fraction==c.display.split_fraction);
    }
    std::filesystem::remove(path);
}
