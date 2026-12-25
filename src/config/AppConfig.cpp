#include "core/IqSampleFormat.h"
#include "config/AppConfig.h"
#include "core/Types.h"
#include "core/SourceCatalog.h"
#include "core/TuningLimits.h"

#include <spdlog/spdlog.h>
#include <toml++/toml.hpp>
#include <QLockFile>
#include <QString>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace sdrx {
namespace {

void message(std::string* output, const std::string& value) {
    if (output != nullptr) {
        *output = value;
    }
}

std::optional<double> number(const toml::node_view<const toml::node>& node) {
    if (auto value = node.value<double>(); value && std::isfinite(*value)) {
        return *value;
    }
    if (auto value = node.value<std::int64_t>()) {
        return static_cast<double>(*value);
    }
    return std::nullopt;
}

bool validRgb(const std::string& value) {
    return value.size() == 7 && value.front() == '#'
        && value.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos;
}

void readNumber(const toml::node_view<const toml::node>& node, double& destination) {
    if (auto value = number(node)) {
        destination = *value;
    }
}

std::string text(const toml::node_view<const toml::node>& node, const std::string& fallback) {
    return node.value<std::string>().value_or(fallback);
}

bool boolean(const toml::node_view<const toml::node>& node, bool fallback) {
    return node.value<bool>().value_or(fallback);
}

int integer(const toml::node_view<const toml::node>& node, int fallback, int minimum, int maximum) {
    if (auto value = number(node)) {
        return static_cast<int>(std::llround(std::clamp(*value, static_cast<double>(minimum),
                                                       static_cast<double>(maximum))));
    }
    return fallback;
}

double finiteClamp(double value, double minimum, double maximum, double fallback) {
    return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
}

std::string canonicalMode(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    if (value.starts_with("X-") && value.size()>=3 && value.size()<=15 && value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789",2)==value.npos) return value;
    if (value == "NFM" || value == "AM" || value == "WFM" || value == "USB" || value == "LSB"
        || value == "CW" || value == "DSB" || value == "RAW") {
        return value;
    }
    return "NFM";
}

toml::table section(const toml::table& root, std::string_view name) {
    if (const auto* existing = root[name].as_table()) {
        return *existing;
    }
    return {};
}

void migrate(toml::table& root, int fromVersion) {
    if (fromVersion < 1) {
        // Schema 0 used [radio] for the source section.
        if (const toml::table* radio = root["radio"].as_table()) {
            if (!root["source"].is_table()) {
                root.insert_or_assign("source", *radio);
            }
            root.erase("radio");
        }
    }
    if (fromVersion < 3) {
        if (auto* display = root["display"].as_table()) {
            // Upgrade the old default pair. Profiles with a customized cap
            // retain their explicit rates, including a 30 on the other plot.
            const toml::table& previous = *display;
            if (number(previous["spectrum_rate"]).value_or(30.0) == 30.0
                && number(previous["waterfall_rate"]).value_or(30.0) == 30.0) {
                display->insert_or_assign("spectrum_rate", 0.0);
                display->insert_or_assign("waterfall_rate", 0.0);
            }
        }
    }
    root.insert_or_assign("schema_version", static_cast<std::int64_t>(kConfigSchemaVersion));
}

void loadSoapyProfile(const toml::table& table, SoapyProfileConfig& profile) {
    profile.device_args = text(table["device_args"], profile.device_args);
    readNumber(table["soapy_sample_rate"], profile.soapy_sample_rate);
    profile.frontend.channel = integer(table["rx_channel"],0,0,255);
    profile.frontend.referenceChannel=integer(table["rx_reference_channel"],-1,-1,255);
    profile.frontend.clockSource = text(table["clock_source"],{});
    profile.frontend.timeSource = text(table["time_source"],{});
    profile.frontend.trackingFilter = boolean(table["tracking_filter"],false);
    profile.frontend.hdr = boolean(table["hdr"],false);
    profile.frontend.antenna = text(table["antenna"], {});
    readNumber(table["rf_bandwidth_hz"], profile.frontend.bandwidthHz);
    if (const auto* stages = table["gain_stages"].as_table()) {
        for (const auto& [name, node] : *stages) {
            if (const auto value = node.value<double>())
                profile.frontend.gainStages.emplace(std::string(name.str()), *value);
        }
    }
    readNumber(table["device_gain"], profile.device_gain);
    readNumber(table["device_ppm"], profile.device_ppm);
    profile.hardware_agc = boolean(table["hardware_agc"], profile.hardware_agc);
    profile.direct_sampling = integer(table["direct_sampling"], profile.direct_sampling, 0, 2);
    profile.rtl_agc = boolean(table["rtl_agc"], profile.rtl_agc);
    profile.offset_tuning = boolean(table["offset_tuning"], profile.offset_tuning);
    profile.bias_tee = boolean(table["bias_tee"], profile.bias_tee);
    profile.frequency_shift_enabled = boolean(table["frequency_shift_enabled"], profile.frequency_shift_enabled);
    readNumber(table["frequency_shift_hz"], profile.frequency_shift_hz);
    profile.bitpack = boolean(table["bitpack"], profile.bitpack);
    profile.decimation = static_cast<unsigned>(integer(table["decimation"], 1, 1, 32));
    profile.airspy.gainMode = static_cast<AirspyGainMode>(integer(table["airspy_gain_mode"], 0, 0, 2));
    profile.airspy.gainIndex = integer(table["airspy_gain_index"], profile.airspy.gainIndex, 0, kAirspyMaxGainIndex);
    profile.airspy.spyVerter = boolean(table["spyverter"], profile.airspy.spyVerter);
    readNumber(table["spyverter_ppm"], profile.airspy.spyVerterPpm);
}

void writeSoapyProfile(toml::table& table, const SoapyProfileConfig& profile) {
    table.insert_or_assign("device_args", profile.device_args);
    table.insert_or_assign("soapy_sample_rate", profile.soapy_sample_rate);
    table.insert_or_assign("rx_channel", static_cast<int>(profile.frontend.channel));
    table.insert_or_assign("rx_reference_channel",profile.frontend.referenceChannel);
    table.insert_or_assign("clock_source",profile.frontend.clockSource);
    table.insert_or_assign("time_source",profile.frontend.timeSource);
    table.insert_or_assign("tracking_filter",profile.frontend.trackingFilter);
    table.insert_or_assign("hdr",profile.frontend.hdr);
    table.insert_or_assign("antenna", profile.frontend.antenna);
    table.insert_or_assign("rf_bandwidth_hz", profile.frontend.bandwidthHz);
    toml::table gainStages;
    for (const auto& [name, db] : profile.frontend.gainStages) gainStages.insert(name, db);
    table.insert_or_assign("gain_stages", std::move(gainStages));
    table.insert_or_assign("device_gain", profile.device_gain);
    table.insert_or_assign("device_ppm", profile.device_ppm);
    table.insert_or_assign("hardware_agc", profile.hardware_agc);
    table.insert_or_assign("direct_sampling", profile.direct_sampling);
    table.insert_or_assign("rtl_agc", profile.rtl_agc);
    table.insert_or_assign("offset_tuning", profile.offset_tuning);
    table.insert_or_assign("bias_tee", profile.bias_tee);
    table.insert_or_assign("frequency_shift_enabled", profile.frequency_shift_enabled);
    table.insert_or_assign("frequency_shift_hz", profile.frequency_shift_hz);
    table.insert_or_assign("bitpack", profile.bitpack);
    table.insert_or_assign("decimation", static_cast<int>(profile.decimation));
    table.insert_or_assign("airspy_gain_mode", static_cast<int>(profile.airspy.gainMode));
    table.insert_or_assign("airspy_gain_index", profile.airspy.gainIndex);
    table.insert_or_assign("spyverter", profile.airspy.spyVerter);
    table.insert_or_assign("spyverter_ppm", profile.airspy.spyVerterPpm);
}

void validateSoapyProfile(SoapyProfileConfig& profile) {
    if (!std::isfinite(profile.soapy_sample_rate) || profile.soapy_sample_rate < 24000.0
        || profile.soapy_sample_rate > kMaxSourceSampleRate) profile.soapy_sample_rate = 0.0;
    if (profile.frontend.antenna.size() > 256) profile.frontend.antenna.clear();
    if (!std::isfinite(profile.frontend.bandwidthHz) || profile.frontend.bandwidthHz < 0.0
        || profile.frontend.bandwidthHz > kMaxSourceSampleRate) profile.frontend.bandwidthHz = -1.0;
    std::erase_if(profile.frontend.gainStages, [](const auto& stage) {
        return stage.first.empty() || stage.first.size() > 128 || !std::isfinite(stage.second);
    });
    profile.device_gain = finiteClamp(profile.device_gain, -100.0, 150.0, 20.0);
    profile.device_ppm = finiteClamp(profile.device_ppm, -1000.0, 1000.0, 0.0);
    profile.direct_sampling = std::clamp(profile.direct_sampling, 0, 2);
    profile.frequency_shift_hz = finiteClamp(profile.frequency_shift_hz, -9999999999.0, 9999999999.0, 0.0);
    if (profile.device_args.size() > 4096) profile.device_args.clear();
    if (profile.decimation > 32 || !std::has_single_bit(profile.decimation)) profile.decimation = 1;
    profile.airspy.gainIndex = std::clamp(profile.airspy.gainIndex, 0, kAirspyMaxGainIndex);
    profile.airspy.spyVerterPpm = finiteClamp(profile.airspy.spyVerterPpm, -kSpyVerterMaxPpm, kSpyVerterMaxPpm, 0.0);
}

void loadAudioIq(const toml::table& table, AudioIqSettings& settings) {
    settings.inputId = text(table["input_id"], settings.inputId);
    settings.sampleRate = integer(table["sample_rate"], settings.sampleRate, 44100, 192000);
    settings.swapIq = boolean(table["swap_iq"], settings.swapIq);
    settings.ppm = integer(table["ppm"], settings.ppm, -200, 200);
    settings.lna = integer(table["lna"], settings.lna, 0, 14);
    settings.mixer = boolean(table["mixer"], settings.mixer);
    settings.ifGain = integer(table["if_gain"], settings.ifGain, 0, 59);
    settings.biasTee = boolean(table["bias_tee"], settings.biasTee);
}

void writeAudioIq(toml::table& source, std::string_view key, const AudioIqSettings& settings) {
    auto table = section(source, key);
    table.insert_or_assign("input_id", settings.inputId);
    table.insert_or_assign("sample_rate", settings.sampleRate);
    table.insert_or_assign("swap_iq", settings.swapIq);
    table.insert_or_assign("ppm", settings.ppm);
    table.insert_or_assign("lna", settings.lna);
    table.insert_or_assign("mixer", settings.mixer);
    table.insert_or_assign("if_gain", settings.ifGain);
    table.insert_or_assign("bias_tee", settings.biasTee);
    source.insert_or_assign(key, std::move(table));
}

void validateAudioIq(AudioIqSettings& settings, AudioIqKind kind) {
    if (settings.inputId.size() > 1024) settings.inputId.clear();
    if (!validAudioIqRate(settings.sampleRate)) settings.sampleRate = 96000;
    if (kind == AudioIqKind::FuncubePro) {
        settings.sampleRate = 96000;
        if (!validFuncubeProGain(settings.lna)) settings.lna = 8;
        settings.biasTee = false;
    }
    if (kind == AudioIqKind::FuncubePlus) {
        settings.sampleRate = 192000;
        settings.lna = std::clamp(settings.lna, 0, 1);
    }
    settings.ppm = std::clamp(settings.ppm, -200, 200);
    settings.ifGain = std::clamp(settings.ifGain, 0, 59);
}

bool replaceAtomically(const std::filesystem::path& temporary, const std::filesystem::path& path,
                       std::string* error) {
#if defined(_WIN32)
    std::error_code existsError;
    const bool exists = std::filesystem::exists(path, existsError);
    if (existsError) {
        message(error, existsError.message());
        return false;
    }
    // The replacement lives in the same directory and hence on the same volume.
    // Never delete the destination as a fallback: a failed save must preserve it.
    const BOOL replaced = exists
        ? ReplaceFileW(path.c_str(), temporary.c_str(), nullptr, 0, nullptr, nullptr)
        : MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH);
    if (!replaced) {
        const std::error_code nativeError(static_cast<int>(GetLastError()), std::system_category());
        message(error, nativeError.message());
        return false;
    }
#else
    std::error_code filesystemError;
    std::filesystem::rename(temporary, path, filesystemError);
    if (filesystemError) {
        message(error, filesystemError.message());
        return false;
    }
#endif
    return true;
}

} // namespace

AppConfig AppConfig::load(const std::filesystem::path& path, std::string* warning) {
    message(warning, {});
    AppConfig config;
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    if (error) {
        config.writable = false;
        message(warning, "无法检查配置文件，已禁止覆盖: " + error.message());
        return config;
    }
    if (!exists) {
        config.revision_=std::make_shared<Revision>(path,std::nullopt);
        return config;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        config.writable = false;
        message(warning, "无法读取配置文件，已禁止覆盖");
        return config;
    }
    const std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (input.bad()) {
        config.writable = false;
        message(warning, "配置文件读取失败，已禁止覆盖");
        return config;
    }

    toml::table root;
    try {
        root = toml::parse(contents);
    } catch (const toml::parse_error& exception) {
        config.writable = false;
        message(warning, "配置文件解析失败，使用默认值并保留原文件: "
                             + std::string(exception.description()));
        spdlog::warn("Config parse failed; original file preserved: {}",
                     std::string(exception.description()));
        return config;
    }

    // Unversioned files belong to the original format. Avoid narrowing a future
    // 64-bit version before comparing it to the supported schema.
    std::int64_t schemaVersion = root["radio"].is_table() ? 0 : 1;
    if (root.contains("schema_version")) {
        const auto value = root["schema_version"].value<std::int64_t>();
        if (!value || *value < 0) {
            config.writable = false;
            message(warning, "配置文件版本无效，使用默认值并保留原文件");
            return config;
        }
        schemaVersion = *value;
    }
    if (schemaVersion > kConfigSchemaVersion) {
        config.writable = false;
        message(warning, "配置文件版本高于当前程序，使用默认值并保留原文件");
        return config;
    }
    if (schemaVersion < kConfigSchemaVersion) {
        auto backup = path;
        backup += ".v" + std::to_string(schemaVersion) + ".bak";
        // Preserve the first original backup across repeated application starts.
        std::filesystem::copy_file(path, backup, std::filesystem::copy_options::skip_existing, error);
        if (error) {
            config.writable = false;
            message(warning, "配置迁移备份失败，已禁止覆盖: " + error.message());
            return config;
        }
        migrate(root, static_cast<int>(schemaVersion));
        spdlog::info("Config migrated from schema {} to {}", schemaVersion, kConfigSchemaVersion);
    }

    if (const toml::table* source = root["source"].as_table()) {
        config.source.type = text((*source)["type"], config.source.type);
        config.source.demo_mode = text((*source)["demo_mode"], config.source.demo_mode);
        config.source.wav_path = text((*source)["wav_path"], config.source.wav_path);
        const auto legacyFileType = config.source.type == "raw" || config.source.type == "sigmf"
            ? config.source.type : config.source.file_type;
        config.source.file_type = text((*source)["file_type"], legacyFileType);
        readNumber((*source)["center_frequency"], config.source.center_frequency);
        readNumber((*source)["sample_rate"], config.source.sample_rate);
        auto& tcp = config.source.rtlTcp;
        tcp.host = text((*source)["rtl_tcp_host"], tcp.host);
        tcp.port = integer((*source)["rtl_tcp_port"], tcp.port, 1, 65535);
        tcp.sampleRate = integer((*source)["rtl_tcp_rate"], tcp.sampleRate, 225001, 3200000);
        tcp.gainTenthsDb = integer((*source)["rtl_tcp_gain_tenths"], tcp.gainTenthsDb, -200, 600);
        tcp.ppm = integer((*source)["rtl_tcp_ppm"], tcp.ppm, -200, 200);
        tcp.tunerAgc = boolean((*source)["rtl_tcp_tuner_agc"], tcp.tunerAgc);
        config.source.autoReconnect = boolean((*source)["auto_reconnect"], false);
        loadSoapyProfile(*source, config.source);
        const auto* activeChoice = findSourceChoice(config.source.type);
        config.source.soapyProfile = text((*source)["soapy_profile"], activeChoice && activeChoice->backend == 2
            ? config.source.type : "soapy");
        if (config.source.soapy_sample_rate == 0.0 && !config.source.device_args.empty())
            config.source.soapy_sample_rate = config.source.sample_rate;
        if (const auto* profiles = (*source)["soapy_profiles"].as_table()) {
            for (const auto& [key, node] : *profiles) {
                const auto* choice = findSourceChoice(key.str());
                if (choice && choice->backend == 2 && node.is_table())
                    loadSoapyProfile(*node.as_table(), config.source.soapyProfiles[std::string(key.str())]);
            }
        }
        config.source.remember_band_gain = boolean((*source)["remember_band_gain"], false);
        if (const auto* profiles = (*source)["rx_buffers"].as_table()) {
            for (const auto& [key, node] : *profiles) {
                if (config.source.rxBuffers.size() >= 256) break;
                const auto* table = node.as_table();
                if (!table || key.str().empty() || key.str().size() > 4352) continue;
                const auto mode = text((*table)["mode"], "");
                const auto size = (*table)["size"].value_or(0LL);
                const auto count = (*table)["count"].value_or(0LL);
                if ((mode != "driver" && mode != "auto" && mode != "manual") ||
                    size < 0 || size > 1048576 || count < 0 || count > 64) continue;
                config.source.rxBuffers.emplace(key.str(), RxBufferSettings{
                    mode == "auto" ? RxBufferMode::Automatic : mode == "manual" ? RxBufferMode::Manual : RxBufferMode::Driver,
                    int(size), int(count)});
            }
        }
        if (const auto* gains = (*source)["band_gains"].as_table()) {
            for (const auto& [key, node] : *gains) {
                if (config.source.bandGains.size() >= 1024) break;
                auto gain = number(toml::node_view<const toml::node>(node));
                if (gain && std::abs(*gain) <= 200 && key.str().size() <= 1024) config.source.bandGains.emplace(key.str(), *gain);
            }
        }
        if (const auto* centers = (*source)["centers"].as_table()) {
            for (const auto& [key, node] : *centers)
                if (findSourceChoice(key.str()))
                    if (const auto hz = number(toml::node_view<const toml::node>(node)); hz && *hz >= 1.0 && *hz < 1e10)
                        config.source.centers.emplace(key.str(), *hz);
        }
        for (auto [name, settings] : {std::pair{"kiwi",&config.source.kiwi},{"udp_iq",&config.source.udp},{"remoteiq",&config.source.remoteIq}})
            if (const auto* sub=(*source)[name].as_table()) {settings->host=text((*sub)["host"],settings->host);settings->rate=integer((*sub)["rate"],settings->rate,1000,8000000);settings->port=integer((*sub)["port"],settings->port,1,65535);}
        if (const auto* values = (*source)["spyserver"].as_table()) {
            auto& settings = config.source.spyServer;
            settings.host = text((*values)["host"], settings.host);
            settings.port = integer((*values)["port"], settings.port, 1, 65535);
            settings.decimation = integer((*values)["decimation"], settings.decimation, -1, 16);
            settings.format = integer((*values)["format"], settings.format, 1, 4);
            settings.gainIndex = integer((*values)["gain_index"], settings.gainIndex, -1, 65535);
        }
        if (const auto* values = (*source)["rfspace"].as_table()) {
            auto& settings = config.source.rfspace;
            settings.host = text((*values)["host"], settings.host);
            settings.port = integer((*values)["port"], settings.port, 1, 65535);
            settings.sampleRate = integer((*values)["sample_rate"], settings.sampleRate, kRfspaceMinRate, kRfspaceMaxRate16);
            settings.bits = integer((*values)["bits"], settings.bits, 16, 24);
            settings.attenuationDb = integer((*values)["attenuation_db"], settings.attenuationDb, -30, 0);
            settings.frequencyShiftHz = integer((*values)["frequency_shift_hz"], 0, -kMaxConverterShiftHz, kMaxConverterShiftHz);
        }
        if (const auto* values = (*source)["aor_iq"].as_table()) {
            auto& settings = config.source.aorIq;
            settings.serialPort = integer((*values)["serial_port"], settings.serialPort, 0, 256);
            settings.sampleRate = integer((*values)["sample_rate"], settings.sampleRate, 0, 100000000);
            settings.antenna = integer((*values)["antenna"], settings.antenna, -1, 2);
            settings.attenuator = integer((*values)["attenuator"], settings.attenuator, -1, 4);
            settings.frequencyShiftHz = integer((*values)["frequency_shift_hz"], 0, -kMaxConverterShiftHz, kMaxConverterShiftHz);
        }
        if (const auto* values = (*source)["audio_iq"].as_table()) loadAudioIq(*values, config.source.audioIq);
        if (const auto* values = (*source)["funcube"].as_table()) loadAudioIq(*values, config.source.funcube);
        if (const auto* values = (*source)["funcube_plus"].as_table()) loadAudioIq(*values, config.source.funcubePlus);
        config.source.remove_dc = boolean((*source)["remove_dc"], false);
        config.source.iq_correction = boolean((*source)["iq_correction"], config.source.iq_correction);
        config.source.invert_spectrum = boolean((*source)["invert_spectrum"], config.source.invert_spectrum);
        config.source.file_channel = integer((*source)["file_channel"], 0, 0, 63);
        config.source.file_capture = integer((*source)["file_capture"], -1, -1, 1000000);
        config.source.file_loop = boolean((*source)["file_loop"], config.source.file_loop);
        config.source.demo_free_tuning = boolean((*source)["demo_free_tuning"], config.source.demo_free_tuning);
        readNumber((*source)["raw_sample_rate"], config.source.raw_sample_rate);
        readNumber((*source)["raw_center_frequency"], config.source.raw_center_frequency);
        config.source.raw_format = text((*source)["raw_format"], config.source.raw_format);
    }
    for (int i = 0; i < kMaxVfos; ++i) {
        const auto* table = root[std::string("if_") + char('a' + i)].as_table();
        if (!table) continue;
        auto& s = config.ifSettings[i];
        for (auto field : ifFlags) s.*field.member = boolean((*table)[field.key], s.*field.member);
        for (auto field : ifNumbers) readNumber((*table)[field.key], s.*field.member);
        if (const auto* notches = (*table)["notches"].as_array()) {
            for (const auto& entry : *notches) {
                if (s.notchCount == s.maxNotches) break;
                const auto* row = entry.as_table();
                if (!row) continue;
                auto hz = number((*row)["frequency_hz"]);
                if (!hz) continue;
                auto& notch = s.notches[s.notchCount++];
                notch.frequencyHz = *hz;
                readNumber((*row)["width_hz"], notch.widthHz);
                readNumber((*row)["depth_db"], notch.depthDb);
            }
        }
    }
    if (const auto* analysis = root["analysis"].as_table()) {
        if (const auto* inputs = (*analysis)["inputs"].as_table()) {
            for (const auto& [name, value] : *inputs) {
                const int id = vfoId(name.str());
                auto source = value.value<std::string>();
                const int from = source ? vfoId(*source) : -1;
                if (id >= 0 && from >= 0 && id != from) config.analysisInputs[id] = from;
            }
        }
        readNumber((*analysis)["integration_seconds"], config.integrationSeconds);
        readNumber((*analysis)["snr_interval_seconds"], config.snrIntervalSeconds);
    }
    if (const toml::table* demod = root["demod"].as_table()) {
        config.demod.mode = text((*demod)["mode"], config.demod.mode);
        readNumber((*demod)["offset_hz"], config.demod.offset_hz);
        readNumber((*demod)["bandwidth_hz"], config.demod.bandwidth_hz);
        readNumber((*demod)["cw_shift_hz"], config.demod.cw_shift_hz);
        config.demod.multipath = boolean((*demod)["multipath"], config.demod.multipath);
        config.demod.anti_fading = boolean((*demod)["anti_fading"], config.demod.anti_fading);
        config.demod.lock_carrier = boolean((*demod)["lock_carrier"], config.demod.lock_carrier);
        config.demod.sticky_lock = boolean((*demod)["sticky_lock"], config.demod.sticky_lock);
    }
    if (const toml::table* display = root["display"].as_table()) {
        if (auto value = number((*display)["fft_size"])) {
            config.display.fft_size = static_cast<std::size_t>(
                std::llround(std::clamp(*value, double(kMinDisplayFftSize), double(kMaxFftSize))));
        }
        config.display.window = text((*display)["window"], config.display.window);
        readNumber((*display)["smoothing"], config.display.smoothing);
        config.display.spectrum_decay = config.display.smoothing;
        readNumber((*display)["spectrum_decay"], config.display.spectrum_decay);
        config.display.gpu_fft = boolean((*display)["gpu_fft"], true);
        readNumber((*display)["fft_overlap_percent"], config.display.fft_overlap_percent);
        readNumber((*display)["spectrum_rate"], config.display.spectrum_rate);
        readNumber((*display)["waterfall_attack"], config.display.waterfall_attack);
        readNumber((*display)["waterfall_decay"], config.display.waterfall_decay);
        config.display.view = integer((*display)["view"], config.display.view, 0, 2);
        const int legacyTheme = integer((*display)["theme"], 0, 0, 2);
        config.display.theme = text((*display)["theme"], legacyTheme == 2 ? "light" : "dark") == "light" ? 1 : 0;
        config.display.accent_color = text((*display)["accent_color"], legacyTheme == 1 ? "#91c4ff" : "");
        config.display.fill_style = integer((*display)["fill_style"], config.display.fill_style, 0, 3);
        config.display.spectrum_colormap = integer((*display)["spectrum_colormap"], config.display.spectrum_colormap, 0, 5);
        config.display.spectrum_low = text((*display)["spectrum_low"], config.display.spectrum_low);
        config.display.spectrum_high = text((*display)["spectrum_high"], config.display.spectrum_high);
        config.display.waterfall_low = text((*display)["waterfall_low"], config.display.waterfall_low);
        config.display.waterfall_high = text((*display)["waterfall_high"], config.display.waterfall_high);
        config.display.marker_color = text((*display)["marker_color"], config.display.marker_color);
        config.display.mark_peak = (*display)["mark_peak"].value_or(config.display.mark_peak);
        config.display.time_markers = (*display)["time_markers"].value_or(config.display.time_markers);
        readNumber((*display)["db_min"], config.display.db_min);
        readNumber((*display)["db_max"], config.display.db_max);
        config.display.waterfall_independent = boolean((*display)["waterfall_independent"], false);
        config.display.waterfall_db_min = config.display.db_min;
        config.display.waterfall_db_max = config.display.db_max;
        readNumber((*display)["waterfall_db_min"], config.display.waterfall_db_min);
        readNumber((*display)["waterfall_db_max"], config.display.waterfall_db_max);
        config.display.colormap = integer((*display)["colormap"], config.display.colormap, 0, 5);
        readNumber((*display)["zoom"], config.display.zoom);
        readNumber((*display)["view_offset_hz"], config.display.view_offset_hz);
        readNumber((*display)["split_fraction"], config.display.split_fraction);
        config.display.peak_hold = boolean((*display)["peak_hold"], config.display.peak_hold);
        readNumber((*display)["waterfall_rate"], config.display.waterfall_rate);
        config.display.language = text((*display)["language"], config.display.language);
        readNumber((*display)["ui_scale"], config.display.ui_scale);
        config.display.font_family = text((*display)["font_family"], config.display.font_family);
        config.display.sidebar_right = boolean((*display)["sidebar_right"], false);
        config.display.sidebar_width = integer((*display)["sidebar_width"], 0, 0, 600);
        config.display.s9_auto=boolean((*display)["s9_auto"], !display->contains("s9_dbm"));
        readNumber((*display)["s9_dbm"], config.display.s9_dbm);
        config.display.show_sidebar = boolean((*display)["show_sidebar"], config.display.show_sidebar);
        config.display.show_bookmarks = boolean((*display)["show_bookmarks"], config.display.show_bookmarks);
        config.display.color_trace = boolean((*display)["color_trace"], config.display.color_trace);
        config.display.show_band_plan = boolean((*display)["show_band_plan"], config.display.show_band_plan);
        readNumber((*display)["power_offset_db"], config.display.power_offset_db);
        config.display.device_curve = boolean((*display)["device_curve"], false);
        if (const auto* points = (*display)["power_references"].as_array()) {
            for (const auto& row : *points) {
                const auto* p = row.as_table();
                if (!p) continue;
                const auto gain = (*p)["gain_centidb"].value<int>();
                const auto hz = (*p)["hz"].value<long long>();
                const auto offset = (*p)["offset_db"].value<double>();
                if (gain && hz && offset) {
                    PowerReference point{text((*p)["profile"],""),*gain,*hz,*offset};
                    point.referenceSource=text((*p)["reference_source"],"");
                    point.environment=text((*p)["environment"],"");
                    point.measuredUtc=(*p)["measured_utc"].value_or(0LL);
                    point.expiresUtc=(*p)["expires_utc"].value_or(0LL);
                    point.referenceChannel=(*p)["reference_channel"].value_or(-1);
                    point.samples=(*p)["samples"].value_or(0LL);
                    point.sampleRate=(*p)["sample_rate"].value_or(0.);
                    point.meanPower=(*p)["mean_power"].value_or(0.);
                    point.variance=(*p)["power_variance"].value_or(0.);
                    point.lossDb=(*p)["loss_db"].value_or(0.);
                    point.uncertaintyDb=(*p)["uncertainty_db"].value_or(-1.);
                    config.display.calibration.record(std::move(point));
                }
            }
        }
        config.display.calibrated_power = boolean((*display)["calibrated_power"], config.display.calibrated_power);
    }
    if (const toml::table* audio = root["audio"].as_table()) {
        config.audio.subtone = text((*audio)["subtone"], "");
        if (auto* outputs=(*audio)["vfo_outputs"].as_table()) {
            for (int id=0; id<kMaxVfos; ++id) config.audio.vfoOutputs[id]=text((*outputs)[vfoName(id)],{});
        }
        config.audio.monitor_route = text((*audio)["monitor_route"], config.audio.monitor_route);
        config.audio.output_id = text((*audio)["output_id"], config.audio.output_id);
        readNumber((*audio)["volume"], config.audio.volume);
        readNumber((*audio)["squelch_db"], config.audio.squelch_db);
        config.audio.snr_squelch = boolean((*audio)["snr_squelch"], false);
        readNumber((*audio)["snr_threshold_db"], config.audio.snr_threshold_db);
        config.audio.squelch_enabled = boolean((*audio)["squelch_enabled"], config.audio.squelch_enabled);
        config.audio.deemphasis = boolean((*audio)["deemphasis"], config.audio.deemphasis);
        config.audio.muted = boolean((*audio)["muted"], config.audio.muted);
        config.audio.agc_enabled = boolean((*audio)["agc_enabled"], config.audio.agc_enabled);
        // Profiles predating the independent switch ran the chain when AGC was on.
        config.audio.plugins_enabled = boolean((*audio)["plugins_enabled"], config.audio.agc_enabled);
        config.audio.wfm_stereo = boolean((*audio)["wfm_stereo"], config.audio.wfm_stereo);
        config.audio.rds_af_follow = boolean((*audio)["rds_af_follow"], false);
        config.audio.rds_enabled = boolean((*audio)["rds_enabled"], config.audio.rds_enabled);
        readNumber((*audio)["deemphasis_us"], config.audio.deemphasis_us);
        config.audio.noise_blanker = boolean((*audio)["noise_blanker"], config.audio.noise_blanker);
        readNumber((*audio)["noise_blanker_threshold"], config.audio.noise_blanker_threshold);
        config.audio.noise_reduction = boolean((*audio)["noise_reduction"], config.audio.noise_reduction);
        readNumber((*audio)["noise_reduction_strength"], config.audio.noise_reduction_strength);
        config.audio.notch_enabled = boolean((*audio)["notch_enabled"], config.audio.notch_enabled);
        readNumber((*audio)["notch_hz"], config.audio.notch_hz);
        readNumber((*audio)["notch_width_hz"], config.audio.notch_width_hz);
        readNumber((*audio)["agc_threshold_db"], config.audio.agc_threshold_db);
        readNumber((*audio)["agc_decay_ms"], config.audio.agc_decay_ms);
        config.audio.agc_hang = boolean((*audio)["agc_hang"], config.audio.agc_hang);
        config.audio.latency_ms = integer((*audio)["latency_ms"], config.audio.latency_ms, 20, 250);
        config.audio.unity_gain = boolean((*audio)["unity_gain"], config.audio.unity_gain);
        config.audio.filter_custom = boolean((*audio)["filter_custom"], config.audio.filter_custom);
        readNumber((*audio)["filter_highpass_hz"], config.audio.filter_highpass_hz);
        readNumber((*audio)["filter_lowpass_hz"], config.audio.filter_lowpass_hz);
        config.audio.output_filter = boolean((*audio)["output_filter"], config.audio.output_filter);
        readNumber((*audio)["primary_mix"], config.audio.primary_mix);
        readNumber((*audio)["primary_pan"], config.audio.primary_pan);
        readNumber((*audio)["pan"], config.audio.pan);
        readNumber((*audio)["noise_blanker_pulse_us"], config.audio.noise_blanker_pulse_us);
        readNumber((*audio)["noise_blanker_window_ms"], config.audio.noise_blanker_window_ms);
        config.audio.audio_blanker = boolean((*audio)["audio_blanker"], config.audio.audio_blanker);
        readNumber((*audio)["audio_blanker_threshold_db"], config.audio.audio_blanker_threshold_db);
        readNumber((*audio)["audio_blanker_pulse_us"], config.audio.audio_blanker_pulse_us);
        readNumber((*audio)["audio_blanker_window_ms"], config.audio.audio_blanker_window_ms);
    }
    config.workspaceState = root["workspace_state"].value<std::string>().value_or("");
    if (const auto* files=root["plugins"]["disabled"].as_array()) {
        for (const auto& entry:*files) {
            const auto file=entry.value<std::string>();
            if (file && !file->empty() && file->size()<=1024 && file->find_first_of("/\\")==std::string::npos)
                config.disabledPlugins.push_back(*file);
        }
    }
    if (const auto* keys = root["shortcuts"].as_table()) {
        for (const auto& [action, node] : *keys)
            if (auto key = node.value<std::string>(); key && key->size() <= 80)
                config.shortcuts.emplace(action.str(), *key);
    }
    if (const auto* table = root["scan"].as_table()) {
        auto& scan = config.scan;
        scan.mode = integer((*table)["mode"], 0, 0, 1);
        scan.dwellMs = integer((*table)["dwell_ms"], 900, 20, 10000);
        scan.hangMs = integer((*table)["hang_ms"], 2700, 0, 30000);
        readNumber((*table)["hold_seconds"], scan.holdSeconds);
        readNumber((*table)["start_hz"], scan.startHz);
        readNumber((*table)["end_hz"], scan.endHz);
        readNumber((*table)["step_hz"], scan.stepHz);
        scan.recordOnHit = boolean((*table)["record_on_hit"], false);
        scan.peakSkip = boolean((*table)["peak_skip"], false);
        scan.autoMode = boolean((*table)["auto_mode"], false);
        if (const auto* excluded = (*table)["excluded_hz"].as_array()) {
            for (const auto& item : *excluded) {
                if (auto hz = item.value<std::int64_t>(); hz && *hz >= 1 && *hz < 10000000000LL)
                    scan.excludedHz.insert(*hz);
                if (scan.excludedHz.size() == 1024) break;
            }
        }
    }
    if (const toml::table* recording = root["recording"].as_table()) {
        config.recording.segment_mb = integer((*recording)["segment_mb"], config.recording.segment_mb, 0, 16384);
        config.recording.audio_channels = integer((*recording)["audio_channels"], config.recording.audio_channels, 1, 2);
        config.recording.iq_bits = integer((*recording)["iq_bits"], 32, 8, 32);
        config.recording.audio_bits = integer((*recording)["audio_bits"], config.recording.audio_bits, 8, 32);
        config.recording.iq_duration_seconds = integer((*recording)["iq_duration_seconds"], config.recording.iq_duration_seconds, 0, 86400);
        config.recording.on_squelch = boolean((*recording)["on_squelch"], false);
        config.recording.audio_route = text((*recording)["audio_route"], config.recording.audio_route);
        config.recording.sigmf = boolean((*recording)["sigmf"], false);
        config.recording.daily_minute = integer((*recording)["daily_minute"], -1, -1, 1439);
        config.recording.daily_seconds = integer((*recording)["daily_seconds"], 1800, 1, 86400);
        config.recording.pre_seconds = integer((*recording)["pre_seconds"], 10, 0, 30);
        config.recording.udp_port = integer((*recording)["udp_port"], 0, 0, 65535);
        config.recording.daily_days = integer((*recording)["daily_days"], 127, 1, 127);
        config.recording.daily_hz = (*recording)["daily_hz"].value_or(0.0);
        if (!validReceiveFrequency(config.recording.daily_hz)) config.recording.daily_hz=0;
        config.recording.daily_last_date = text((*recording)["daily_last_date"], "");
        auto& rec=config.recording;
        rec.once_start_ms=(*recording)["once_start_ms"].value_or(std::int64_t{0});
        rec.once_end_ms=(*recording)["once_end_ms"].value_or(std::int64_t{0});
        rec.once_hz=(*recording)["once_hz"].value_or(0.0);
        if (rec.once_start_ms<=0 || rec.once_end_ms<=rec.once_start_ms || rec.once_end_ms-rec.once_start_ms>86400000 ||
            !validReceiveFrequency(rec.once_hz)) {rec.once_start_ms=rec.once_end_ms=0; rec.once_hz=0;}
        rec.once_id=text((*recording)["once_id"], "");
        rec.daily_id=text((*recording)["daily_id"], "");
        rec.daily_source=text((*recording)["daily_source"], "");
        if (const auto* jobs=(*recording)["jobs"].as_array()) for (const auto& row:*jobs) {
            if (rec.jobs.size()>=32) break;
            const auto* t=row.as_table();
            if (!t) continue;
            RecordingTask job;
            job.id=text((*t)["id"],""); job.source=text((*t)["source"],"");
            job.state=text((*t)["state"],""); job.detail=text((*t)["detail"],"").substr(0,1024);
            job.file=text((*t)["file"],""); job.once=boolean((*t)["once"],false);
            job.conflicted=boolean((*t)["conflict"],false);
            job.startMs=(*t)["start_ms"].value_or(std::int64_t{0});
            job.endMs=(*t)["end_ms"].value_or(std::int64_t{0});
            job.startedMs=(*t)["started_ms"].value_or(std::int64_t{0});
            job.changedMs=(*t)["changed_ms"].value_or(std::int64_t{0});
            job.hz=(*t)["hz"].value_or(0.);
            if (job.id.empty() || job.id.size()>64 || job.source.empty() || job.source.size()>160 ||
                job.startMs<=0 || job.endMs<=job.startMs || job.endMs-job.startMs>86400000 ||
                (job.hz!=0 && !validReceiveFrequency(job.hz)) ||
                std::any_of(rec.jobs.begin(),rec.jobs.end(),[&](auto& j){return j.id==job.id;})) continue;
            rec.jobs.push_back(std::move(job));
        }
        config.recording.write_metadata = boolean((*recording)["write_metadata"], config.recording.write_metadata);
    }
    const auto readChannel = [&](const toml::table& table, SecondaryVfoConfig& c) {
        c.enabled = boolean(table["enabled"], c.enabled);
        readNumber(table["frequency"], c.frequency);
        c.mode = text(table["mode"], c.mode);
        readNumber(table["bandwidth_hz"], c.bandwidth_hz);
        readNumber(table["volume"], c.volume);
        readNumber(table["pan"], c.pan);
        c.subtone = text(table["subtone"], "");
        c.squelch_enabled = boolean(table["squelch_enabled"], config.audio.squelch_enabled);
        c.squelch_db = config.audio.squelch_db;
        readNumber(table["squelch_db"], c.squelch_db);
        c.snr_squelch = boolean(table["snr_squelch"], false);
        readNumber(table["snr_threshold_db"], c.snr_threshold_db);
    };
    if (const auto* table = root["secondary"].as_table()) readChannel(*table, config.secondary);
    for (int id = 2; id < kMaxVfos; ++id) {
        if (const auto* table = root["vfos"][vfoName(id)].as_table()) readChannel(*table, config.extraVfos[id]);
    }
    if (const auto* rig = root["rigctl"].as_table()) {
        config.rig_client = boolean((*rig)["client"], false);
        config.rig_host = text((*rig)["host"], config.rig_host);
        config.rig_port = integer((*rig)["port"], 4532, 1, 65535);
    }
    const toml::table& rootFields = root;
    config.recording_directory = text(rootFields["recording_directory"], config.recording_directory);
    readNumber(rootFields["frequency_step"], config.frequency_step);
    config.demo_index = integer(rootFields["demo_index"], config.demo_index, 0, 6);
    if (const auto* cat = root["cat"].as_table()) config.cat_port = text((*cat)["port"], {});
    if (const auto* bookmarks = root["bookmarks"].as_array()) {
        for (const auto& entry : *bookmarks) {
            if (const auto* bookmark = entry.as_table()) {
                // An absent or non-finite frequency must not silently produce a
                // plausible but unrelated station in the user's bookmark list.
                const auto frequency = number((*bookmark)["frequency"]);
                if (!frequency || !(*frequency > 0.0 && *frequency < 1.0e10)) {
                    continue;
                }
                Bookmark item;
                item.name = text((*bookmark)["name"], {});
                item.frequency = *frequency;
                item.mode = text((*bookmark)["mode"], item.mode);
                readNumber((*bookmark)["bandwidth"], item.bandwidth);
                item.group = text((*bookmark)["group"], {});
                readNumber((*bookmark)["offset_hz"], item.offsetHz);
                item.favorite = boolean((*bookmark)["favorite"], item.favorite);
                item.showOnSpectrum = boolean((*bookmark)["show_on_spectrum"], item.showOnSpectrum);
                config.bookmarks.push_back(std::move(item));
            }
        }
    }

    std::ostringstream preserved;
    preserved << root;
    config.preserved_toml_ = preserved.str();
    config.revision_=std::make_shared<Revision>(path,contents);
    config.schema_version = kConfigSchemaVersion;
    config.validate();
    return config;
}

void AppConfig::normalizeAudioRoutes() {
    for (int id=0;id<kMaxVfos;++id) if (!hasVfo(id) || audio.vfoOutputs[id].size()>2048) audio.vfoOutputs[id].clear();
    if (!canRecordRoute(recording.audio_route)) recording.audio_route = canRecordRoute("mix") ? "mix" : "A";
    if (audio.monitor_route != "mix" && !hasVfo(vfoId(audio.monitor_route))) audio.monitor_route = "mix";
}

void AppConfig::validate() {
    std::erase_if(analysisInputs, [this](const auto& route) { return !hasVfo(route.first) || !hasVfo(route.second); });
    integrationSeconds = finiteClamp(integrationSeconds, 0.1, 120.0, 15);
    snrIntervalSeconds = finiteClamp(snrIntervalSeconds, 0.1, 60.0, 1);
    for (auto& s : ifSettings) {
        const IfSettings defaults;
        for (auto f : ifNumbers) s.*f.member = finiteClamp(s.*f.member, f.low, f.high, defaults.*f.member);
        if (s.lowHz >= s.highHz) { s.lowHz = defaults.lowHz; s.highHz = defaults.highHz; }
        s.notchCount = std::min(s.notchCount, s.maxNotches);
        for (std::size_t i = 0; i < s.notchCount; ++i) {
            auto& n = s.notches[i];
            n.frequencyHz = finiteClamp(n.frequencyHz, s.track ? -50e6 : 1.0, s.track ? 50e6 : kMaxReceiveFrequencyHz, 0);
            n.widthHz = finiteClamp(n.widthHz, 1, 2e6, 300);
            n.depthDb = finiteClamp(n.depthDb, 0, 160, 60);
        }
    }
    if (!findSourceChoice(source.type) || source.type == "file") {
        source.type = "demo";
    }
    if (source.type == "wav" || source.type == "raw" || source.type == "sigmf" || source.type == "sdriq") {
        source.file_type = source.type;
    } else if (source.file_type != "wav" && source.file_type != "raw" && source.file_type != "sigmf" && source.file_type != "sdriq") {
        source.file_type = "wav";
    }
    if (source.demo_mode != "nfm" && source.demo_mode != "am" && source.demo_mode != "wfm"
        && source.demo_mode != "usb" && source.demo_mode != "lsb" && source.demo_mode != "cw"
        && source.demo_mode != "multisignal") {
        source.demo_mode = "nfm";
    }
    if (!std::isfinite(source.sample_rate) || source.sample_rate < 24000.0
        || source.sample_rate > kMaxSourceSampleRate) {
        source.sample_rate = 240000.0;
    }
    if (!std::isfinite(source.center_frequency) || source.center_frequency <= 0.0
        || source.center_frequency >= 1.0e10) {
        source.center_frequency = 100.0e6;
    }
    const auto* soapyChoice = findSourceChoice(source.soapyProfile);
    if (!soapyChoice || soapyChoice->backend != 2) source.soapyProfile = "soapy";
    validateSoapyProfile(source);
    for (auto& [key, profile] : source.soapyProfiles) validateSoapyProfile(profile);
    auto& spy = source.spyServer;
    if (spy.host.empty() || spy.host.size() > 253) spy.host = "127.0.0.1";
    spy.port = std::clamp(spy.port, 1, 65535);
    spy.decimation = std::clamp(spy.decimation, -1, 16);
    spy.format = std::clamp(spy.format, 1, 4);
    spy.gainIndex = std::clamp(spy.gainIndex, -1, 65535);
    auto& rf = source.rfspace;
    if (rf.host.empty() || rf.host.size() > 253) rf.host = "127.0.0.1";
    rf.port = std::clamp(rf.port, 1, 65535);
    normalizeRfspaceFormat(rf);
    if (!validRfspaceAttenuation(rf.attenuationDb)) rf.attenuationDb = 0;
    rf.frequencyShiftHz = std::clamp(rf.frequencyShiftHz, -kMaxConverterShiftHz, kMaxConverterShiftHz);
    auto& aor = source.aorIq;
    aor.serialPort = std::clamp(aor.serialPort, 0, 256);
    if (aor.sampleRate < 24000 || aor.sampleRate > 100000000) aor.sampleRate = 0;
    aor.antenna = std::clamp(aor.antenna, -1, 2);
    aor.attenuator = std::clamp(aor.attenuator, -1, 4);
    aor.frequencyShiftHz = std::clamp(aor.frequencyShiftHz, -kMaxConverterShiftHz, kMaxConverterShiftHz);
    validateAudioIq(source.audioIq, AudioIqKind::SoundCard);
    validateAudioIq(source.funcube, AudioIqKind::FuncubePro);
    validateAudioIq(source.funcubePlus, AudioIqKind::FuncubePlus);
    auto& tcp = source.rtlTcp;
    if (tcp.host.empty() || tcp.host.size() > 253) tcp.host = "localhost";
    if (tcp.port < 1 || tcp.port > 65535) tcp.port = 1234;
    if (!validRtlTcpRate(tcp.sampleRate)) tcp.sampleRate = 2400000;
    tcp.gainTenthsDb = std::clamp(tcp.gainTenthsDb, -200, 600);
    tcp.ppm = std::clamp(tcp.ppm, -200, 200);
    const bool rtlTcp = source.type == "rtl_tcp";
    const auto backend = findSourceChoice(source.type)->backend;
    double inputRate = source.sample_rate;
    if (backend == 2 && source.soapy_sample_rate > 0.0) inputRate = source.soapy_sample_rate / source.decimation;
    else if (backend==11) inputRate=source.udp.rate;
    else if (rtlTcp) inputRate = tcp.sampleRate;
    // Until the stream reports its IQ span, enforce only the supported upper bound.
    else if (source.streamDeterminesRate()) inputRate = kMaxSourceSampleRate;
    else if (backend == 5) inputRate = rf.sampleRate;
    else if (backend == 6) inputRate = source.audioIq.sampleRate;
    else if (backend == 7) inputRate = aor.sampleRate;
    else if (backend == 8) inputRate = 96000;
    else if (backend == 9) inputRate = 192000;
    if (!std::isfinite(source.raw_sample_rate) || source.raw_sample_rate < 24000.0
        || source.raw_sample_rate > kMaxSourceSampleRate) {
        source.raw_sample_rate = 240000.0;
    }
    if (!std::isfinite(source.raw_center_frequency) || source.raw_center_frequency <= 0.0
        || source.raw_center_frequency >= 1.0e10) {
        source.raw_center_frequency = 100.0e6;
    }
    if (!iqFormat(source.raw_format)) {
        source.raw_format = "cf32_le";
    }

    demod.mode = canonicalMode(demod.mode);
    if (backend == 4) source.center_frequency = std::min(source.center_frequency, static_cast<double>(kSpyServerMaxFrequency));
    if (rtlTcp) source.center_frequency = std::min(source.center_frequency, static_cast<double>(kRtlTcpMaxFrequency));
    demod.bandwidth_hz = finiteClamp(demod.bandwidth_hz, minimumBandwidth(demod.mode,inputRate), maximumBandwidth(inputRate), 12500.0);
    const auto [low, high] = tuningRange(inputRate, demod.bandwidth_hz, demod.mode);
    demod.offset_hz = std::clamp(std::isfinite(demod.offset_hz) ? demod.offset_hz : 0.0, low, high);
    demod.cw_shift_hz = finiteClamp(demod.cw_shift_hz, 100.0, 3000.0, 700.0);
    display.fft_size = std::bit_ceil(std::clamp<std::size_t>(display.fft_size, kMinDisplayFftSize, kMaxFftSize));
    if (display.window == "none") {
        display.window = "rectangular";
    } else if (display.window != "rectangular" && display.window != "hann"
               && display.window != "hamming" && display.window != "blackman-harris"
               && display.window != "blackman" && display.window != "flat-top" && display.window != "nuttall") {
        display.window = "blackman-harris";
    }
    display.smoothing = finiteClamp(display.smoothing, 0.0, 0.95, 0.55);
    display.spectrum_decay = finiteClamp(display.spectrum_decay, 0.0, 0.95, display.smoothing);
    display.fft_overlap_percent = finiteClamp(display.fft_overlap_percent, 0.0, kMaxFftOverlapPercent, 0.0);
    if (display.spectrum_rate != 0.0)
        display.spectrum_rate = finiteClamp(display.spectrum_rate, 1.0, kMaxDisplayRefreshRate, 0.0);
    display.waterfall_attack = finiteClamp(display.waterfall_attack, 0.0, 0.95, 0.0);
    display.waterfall_decay = finiteClamp(display.waterfall_decay, 0.0, 0.95, 0.0);
    display.view = std::clamp(display.view, 0, 2);
    display.theme = std::clamp(display.theme, 0, 1);
    if (!validRgb(display.accent_color)) display.accent_color.clear();
    display.fill_style = std::clamp(display.fill_style, 0, 3);
    display.spectrum_colormap = std::clamp(display.spectrum_colormap, 0, 5);
    if (!validRgb(display.spectrum_low)) display.spectrum_low = DisplayConfig{}.spectrum_low;
    if (!validRgb(display.spectrum_high)) display.spectrum_high = DisplayConfig{}.spectrum_high;
    if (!validRgb(display.waterfall_low)) display.waterfall_low = DisplayConfig{}.waterfall_low;
    if (!validRgb(display.waterfall_high)) display.waterfall_high = DisplayConfig{}.waterfall_high;
    if (!validRgb(display.marker_color)) display.marker_color = DisplayConfig{}.marker_color;
    const auto sanitizeDbRange = [](double& floor, double& ceiling) {
        floor = finiteClamp(floor, -200.0, 10.0, -120.0);
        ceiling = finiteClamp(ceiling, -190.0, 20.0, -10.0);
        if (ceiling < floor + 10.0) { floor = -120.0; ceiling = -10.0; }
    };
    display.s9_dbm = finiteClamp(display.s9_dbm, -140.0, 0.0, -73.0);
    sanitizeDbRange(display.db_min, display.db_max);
    sanitizeDbRange(display.waterfall_db_min, display.waterfall_db_max);
    display.colormap = std::clamp(display.colormap, 0, 5);
    display.zoom = finiteClamp(display.zoom, 0.0, kMaxSpectrumZoom, 0.0);
    const bool pendingRate = source.streamDeterminesRate();
    if (!pendingRate && display.zoom > 0.0) display.zoom = effectiveSpectrumZoom(display.zoom, inputRate);
    const double viewLimit = pendingRate ? kMaxSourceSampleRate * 0.5
        : spectrumPanLimit(inputRate, effectiveSpectrumZoom(display.zoom, inputRate));
    display.view_offset_hz = finiteClamp(display.view_offset_hz, -viewLimit, viewLimit, 0.0);
    display.split_fraction = finiteClamp(display.split_fraction,kMinSplitFraction,kMaxSplitFraction,kDefaultSplitFraction);
    if (display.waterfall_rate != 0.0)
        display.waterfall_rate = finiteClamp(display.waterfall_rate, 1.0, kMaxDisplayRefreshRate, 0.0);
    if (display.language != "en" && display.language != "zh_CN") display.language = "zh_CN";
    display.ui_scale = finiteClamp(display.ui_scale, 1.0, 1.5, 1.0);
    if (display.font_family.size() > 256 || std::any_of(display.font_family.begin(), display.font_family.end(),
            [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; })) {
        display.font_family.clear();
    }
    display.power_offset_db = finiteClamp(display.power_offset_db, -150.0, 150.0, 0.0);
    normalizeAudioRoutes();
    audio.primary_mix = finiteClamp(audio.primary_mix, 0.0, 1.0, 1.0);
    audio.primary_pan = finiteClamp(audio.primary_pan, -1.0, 1.0, 0.0);
    audio.volume = finiteClamp(audio.volume, 0.0, 1.0, 0.7);
    audio.squelch_db = finiteClamp(audio.squelch_db, -140.0, 0.0, -95.0);
    if (!std::isfinite(audio.deemphasis_us) || (audio.deemphasis_us != 50.0 && audio.deemphasis_us != 75.0)) {
        audio.deemphasis_us = 75.0;
    }
    audio.noise_blanker_threshold = finiteClamp(audio.noise_blanker_threshold, 2.0, 30.0, 8.0);
    audio.noise_reduction_strength = finiteClamp(audio.noise_reduction_strength, 0.0, 1.0, 0.5);
    audio.notch_hz = finiteClamp(audio.notch_hz, 50.0, 15000.0, 1000.0);
    audio.notch_width_hz = finiteClamp(audio.notch_width_hz, 10.0, 2000.0, 100.0);
    audio.agc_threshold_db = finiteClamp(audio.agc_threshold_db, -100.0, 0.0, -50.0);
    audio.agc_decay_ms = finiteClamp(audio.agc_decay_ms, 20.0, 5000.0, 500.0);
    audio.latency_ms = std::clamp(audio.latency_ms, 20, 250);
    audio.filter_highpass_hz = finiteClamp(audio.filter_highpass_hz, 20.0, 19999.0, 180.0);
    audio.filter_lowpass_hz = finiteClamp(audio.filter_lowpass_hz, 21.0, 20000.0, 3300.0);
    if (audio.filter_lowpass_hz <= audio.filter_highpass_hz) {
        audio.filter_highpass_hz = 180.0;
        audio.filter_lowpass_hz = 3300.0;
    }
    audio.pan = finiteClamp(audio.pan, -1.0, 1.0, 0.0);
    audio.noise_blanker_pulse_us = finiteClamp(audio.noise_blanker_pulse_us, 1.0, 500.0, 12.0);
    audio.noise_blanker_window_ms = finiteClamp(audio.noise_blanker_window_ms, 1.0, 250.0, 2.0);
    audio.audio_blanker_threshold_db = finiteClamp(audio.audio_blanker_threshold_db, 1.0, 29.5, 16.0);
    audio.audio_blanker_pulse_us = finiteClamp(audio.audio_blanker_pulse_us, 1.0, 500.0, 50.0);
    audio.audio_blanker_window_ms = finiteClamp(audio.audio_blanker_window_ms, 1.0, 250.0, 30.0);
    scan.holdSeconds = finiteClamp(scan.holdSeconds, 1, 120, 10);
    if (!(scan.startHz >= 1 && scan.endHz < 1e10 && scan.endHz >= scan.startHz && scan.stepHz >= 1
          && scan.stepHz < 1e10 && (scan.endHz - scan.startHz) / scan.stepHz < 100000)) {
        const ScanConfig defaults;
        scan.startHz = defaults.startHz;
        scan.endHz = defaults.endHz;
        scan.stepHz = defaults.stepHz;
    }
    if (recording.audio_channels != 1) recording.audio_channels = 2;
    if (recording.iq_bits != 8 && recording.iq_bits != 16) recording.iq_bits = 32;
    if (recording.audio_bits != 8 && recording.audio_bits != 16) recording.audio_bits = 32;
    recording.iq_duration_seconds = std::clamp(recording.iq_duration_seconds, 0, 86400);
    recording.segment_mb = std::clamp(recording.segment_mb, 0, 16384);
    audio.snr_threshold_db = finiteClamp(audio.snr_threshold_db, 0.0, 60.0, 10.0);
    auto validateChannel = [&](SecondaryVfoConfig& c) {
        if (!std::isfinite(c.frequency) || c.frequency <= 0.0 || c.frequency >= 1.0e10) {
            c.frequency = 100050000.0;
        }
        c.mode = canonicalMode(c.mode);
        c.bandwidth_hz = finiteClamp(c.bandwidth_hz, minimumBandwidth(c.mode,inputRate), maximumBandwidth(inputRate), 12500.0);
        c.volume = finiteClamp(c.volume, 0.0, 1.0, 0.5);
        c.pan = finiteClamp(c.pan, -1.0, 1.0, 0.0);
        c.squelch_db = finiteClamp(c.squelch_db, -140.0, 0.0, -95.0);
        c.snr_threshold_db = finiteClamp(c.snr_threshold_db, 0.0, 60.0, 10.0);
    };
    validateChannel(secondary);
    for (auto& [id, c] : extraVfos) validateChannel(c);
    if (!cat_port.starts_with("COM") || cat_port.size() < 4 || cat_port.size() > 8 || cat_port[3] == '0'
        || std::any_of(cat_port.begin() + 3, cat_port.end(), [](char c) { return c < '0' || c > '9'; })) cat_port.clear();
    frequency_step = finiteClamp(frequency_step, 1.0, 1.0e8, 1000.0);
    demo_index = std::clamp(demo_index, 0, 6);
    std::erase_if(bookmarks, [](const Bookmark& item) {
        return !std::isfinite(item.frequency) || item.frequency <= 0.0 || item.frequency >= 1.0e10;
    });
    for (Bookmark& bookmark : bookmarks) {
        bookmark.mode = canonicalMode(bookmark.mode);
        if (bookmark.group.size() > 320 || bookmark.group.find('\0') != std::string::npos) bookmark.group.clear();
        if (std::abs(bookmark.offsetHz) > kMaxConverterShiftHz || !validReceiveFrequency(bookmark.targetFrequency()))
            bookmark.offsetHz = 0.0;
        bookmark.bandwidth = finiteClamp(bookmark.bandwidth, minimumBandwidth(bookmark.mode), maximumBandwidth(kMaxSourceSampleRate), 12500.0);
    }
}

bool AppConfig::save(const std::filesystem::path& path, std::string* error, bool* conflict) const {
    if (conflict) *conflict=false;
    message(error, {});
    if (!writable) {
        message(error, "原配置未成功加载或版本不受支持，已禁止覆盖");
        return false;
    }
    AppConfig clean = *this;
    clean.schema_version = kConfigSchemaVersion;
    clean.validate();
    toml::table root;
    if (!preserved_toml_.empty()) {
        root = toml::parse(preserved_toml_);
    }

    auto sourceTable = section(root, "source");
    sourceTable.insert_or_assign("type", clean.source.type);
    sourceTable.insert_or_assign("demo_mode", clean.source.demo_mode);
    sourceTable.insert_or_assign("wav_path", clean.source.wav_path);
    sourceTable.insert_or_assign("file_type", clean.source.file_type);
    sourceTable.insert_or_assign("center_frequency", clean.source.center_frequency);
    sourceTable.insert_or_assign("sample_rate", clean.source.sample_rate);
    const auto& tcp = clean.source.rtlTcp;
    sourceTable.insert_or_assign("rtl_tcp_host", tcp.host);
    sourceTable.insert_or_assign("rtl_tcp_port", tcp.port);
    sourceTable.insert_or_assign("rtl_tcp_rate", tcp.sampleRate);
    sourceTable.insert_or_assign("rtl_tcp_gain_tenths", tcp.gainTenthsDb);
    sourceTable.insert_or_assign("rtl_tcp_ppm", tcp.ppm);
    sourceTable.insert_or_assign("rtl_tcp_tuner_agc", tcp.tunerAgc);
    sourceTable.insert_or_assign("auto_reconnect",clean.source.autoReconnect);
    writeSoapyProfile(sourceTable, clean.source);
    sourceTable.insert_or_assign("soapy_profile", clean.source.soapyProfile);
    auto profiles = section(sourceTable, "soapy_profiles");
    for (const auto& [key, settings] : clean.source.soapyProfiles) {
        auto values = section(profiles, key);
        writeSoapyProfile(values, settings);
        profiles.insert_or_assign(key, std::move(values));
    }
    sourceTable.insert_or_assign("soapy_profiles", std::move(profiles));
    toml::table rxBuffers;
    for (const auto& [key, settings] : clean.source.rxBuffers) {
        const auto mode = settings.mode == RxBufferMode::Automatic ? "auto" :
            settings.mode == RxBufferMode::Manual ? "manual" : "driver";
        rxBuffers.insert_or_assign(key, toml::table{{"mode", mode}, {"size", settings.size}, {"count", settings.count}});
    }
    sourceTable.insert_or_assign("rx_buffers", std::move(rxBuffers));
    sourceTable.insert_or_assign("remember_band_gain", clean.source.remember_band_gain);
    toml::table bandGains;
    for (const auto& [key, gain] : clean.source.bandGains) bandGains.insert_or_assign(key, gain);
    sourceTable.insert_or_assign("band_gains", std::move(bandGains));
    auto centers = section(sourceTable, "centers");
    for (const auto& [key, hz] : clean.source.centers) centers.insert_or_assign(key, hz);
    sourceTable.insert_or_assign("centers", std::move(centers));
    {
        for (auto [name, settings] : {std::pair{"kiwi",&clean.source.kiwi},{"udp_iq",&clean.source.udp},{"remoteiq",&clean.source.remoteIq}}) {
            auto sub=section(sourceTable,name);sub.insert_or_assign("host",settings->host);sub.insert_or_assign("port",settings->port);sub.insert_or_assign("rate",settings->rate);sourceTable.insert_or_assign(name,std::move(sub));
        }
        auto values = section(sourceTable, "spyserver");
        values.insert_or_assign("host", clean.source.spyServer.host);
        values.insert_or_assign("port", clean.source.spyServer.port);
        values.insert_or_assign("decimation", clean.source.spyServer.decimation);
        values.insert_or_assign("format", clean.source.spyServer.format);
        values.insert_or_assign("gain_index", clean.source.spyServer.gainIndex);
        sourceTable.insert_or_assign("spyserver", std::move(values));
    }
    {
        auto values = section(sourceTable, "rfspace");
        values.insert_or_assign("host", clean.source.rfspace.host);
        values.insert_or_assign("port", clean.source.rfspace.port);
        values.insert_or_assign("sample_rate", clean.source.rfspace.sampleRate);
        values.insert_or_assign("bits", clean.source.rfspace.bits);
        values.insert_or_assign("attenuation_db", clean.source.rfspace.attenuationDb);
        values.insert_or_assign("frequency_shift_hz", clean.source.rfspace.frequencyShiftHz);
        sourceTable.insert_or_assign("rfspace", std::move(values));
    }
    {
        auto values = section(sourceTable, "aor_iq");
        values.insert_or_assign("serial_port", clean.source.aorIq.serialPort);
        values.insert_or_assign("sample_rate", clean.source.aorIq.sampleRate);
        values.insert_or_assign("antenna", clean.source.aorIq.antenna);
        values.insert_or_assign("attenuator", clean.source.aorIq.attenuator);
        values.insert_or_assign("frequency_shift_hz", clean.source.aorIq.frequencyShiftHz);
        sourceTable.insert_or_assign("aor_iq", std::move(values));
    }
    writeAudioIq(sourceTable, "audio_iq", clean.source.audioIq);
    writeAudioIq(sourceTable, "funcube", clean.source.funcube);
    writeAudioIq(sourceTable, "funcube_plus", clean.source.funcubePlus);
    sourceTable.insert_or_assign("remove_dc", clean.source.remove_dc);
    sourceTable.insert_or_assign("iq_correction", clean.source.iq_correction);
    sourceTable.insert_or_assign("invert_spectrum", clean.source.invert_spectrum);
    sourceTable.insert_or_assign("file_channel", clean.source.file_channel);
    sourceTable.insert_or_assign("file_capture", clean.source.file_capture);
    sourceTable.insert_or_assign("file_loop", clean.source.file_loop);
    sourceTable.insert_or_assign("demo_free_tuning", clean.source.demo_free_tuning);
    sourceTable.insert_or_assign("raw_sample_rate", clean.source.raw_sample_rate);
    sourceTable.insert_or_assign("raw_center_frequency", clean.source.raw_center_frequency);
    sourceTable.insert_or_assign("raw_format", clean.source.raw_format);

    for (int i = 0; i < kMaxVfos; ++i) {
        const auto name = std::string("if_") + char('a' + i);
        if (i > 1 && !clean.extraVfos.contains(i)) { root.erase(name); continue; }
        auto table = section(root, name);
        const auto& s = clean.ifSettings[i];
        for (auto f : ifFlags) table.insert_or_assign(f.key, s.*f.member);
        for (auto f : ifNumbers) table.insert_or_assign(f.key, s.*f.member);
        toml::array rows;
        for (std::size_t j = 0; j < s.notchCount; ++j) {
            const auto& n = s.notches[j];
            rows.push_back(toml::table{{"frequency_hz", n.frequencyHz}, {"width_hz", n.widthHz}, {"depth_db", n.depthDb}});
        }
        table.insert_or_assign("notches", std::move(rows));
        root.insert_or_assign(name, std::move(table));
    }
    auto analysis = section(root, "analysis");
    toml::table inputs;
    for (const auto& [id, source] : clean.analysisInputs)
        if (clean.hasVfo(id) && clean.hasVfo(source)) inputs.insert(vfoName(id), vfoName(source));
    analysis.insert_or_assign("inputs", std::move(inputs));
    analysis.insert_or_assign("integration_seconds", clean.integrationSeconds);
    analysis.insert_or_assign("snr_interval_seconds", clean.snrIntervalSeconds);
    root.insert_or_assign("analysis", std::move(analysis));
    auto demodTable = section(root, "demod");
    demodTable.insert_or_assign("mode", clean.demod.mode);
    demodTable.insert_or_assign("offset_hz", clean.demod.offset_hz);
    demodTable.insert_or_assign("bandwidth_hz", clean.demod.bandwidth_hz);
    demodTable.insert_or_assign("cw_shift_hz", clean.demod.cw_shift_hz);
    demodTable.insert_or_assign("multipath", clean.demod.multipath);
    demodTable.insert_or_assign("anti_fading", clean.demod.anti_fading);
    demodTable.insert_or_assign("lock_carrier", clean.demod.lock_carrier);
    demodTable.insert_or_assign("sticky_lock", clean.demod.sticky_lock);

    auto displayTable = section(root, "display");
    displayTable.insert_or_assign("fft_size", static_cast<std::int64_t>(clean.display.fft_size));
    displayTable.insert_or_assign("window", clean.display.window);
    displayTable.insert_or_assign("smoothing", clean.display.smoothing);
    displayTable.insert_or_assign("spectrum_decay", clean.display.spectrum_decay);
    displayTable.insert_or_assign("gpu_fft", clean.display.gpu_fft);
    displayTable.insert_or_assign("fft_overlap_percent", clean.display.fft_overlap_percent);
    displayTable.insert_or_assign("spectrum_rate", clean.display.spectrum_rate);
    displayTable.insert_or_assign("waterfall_attack", clean.display.waterfall_attack);
    displayTable.insert_or_assign("waterfall_decay", clean.display.waterfall_decay);
    displayTable.insert_or_assign("view", clean.display.view);
    displayTable.insert_or_assign("theme", clean.display.theme == 1 ? "light" : "dark");
    displayTable.insert_or_assign("accent_color", clean.display.accent_color);
    displayTable.insert_or_assign("fill_style", clean.display.fill_style);
    displayTable.insert_or_assign("spectrum_colormap", clean.display.spectrum_colormap);
    displayTable.insert_or_assign("spectrum_low", clean.display.spectrum_low);
    displayTable.insert_or_assign("spectrum_high", clean.display.spectrum_high);
    displayTable.insert_or_assign("waterfall_low", clean.display.waterfall_low);
    displayTable.insert_or_assign("waterfall_high", clean.display.waterfall_high);
    displayTable.insert_or_assign("marker_color", clean.display.marker_color);
    displayTable.insert_or_assign("mark_peak", clean.display.mark_peak);
    displayTable.insert_or_assign("time_markers", clean.display.time_markers);
    displayTable.insert_or_assign("db_min", clean.display.db_min);
    displayTable.insert_or_assign("db_max", clean.display.db_max);
    displayTable.insert_or_assign("waterfall_independent", clean.display.waterfall_independent);
    displayTable.insert_or_assign("waterfall_db_min", clean.display.waterfall_db_min);
    displayTable.insert_or_assign("waterfall_db_max", clean.display.waterfall_db_max);
    displayTable.insert_or_assign("colormap", clean.display.colormap);
    displayTable.insert_or_assign("zoom", clean.display.zoom);
    displayTable.insert_or_assign("view_offset_hz", clean.display.view_offset_hz);
    displayTable.insert_or_assign("split_fraction", clean.display.split_fraction);
    displayTable.insert_or_assign("peak_hold", clean.display.peak_hold);
    displayTable.insert_or_assign("waterfall_rate", clean.display.waterfall_rate);
    displayTable.insert_or_assign("language", clean.display.language);
    displayTable.insert_or_assign("ui_scale", clean.display.ui_scale);
    displayTable.insert_or_assign("font_family", clean.display.font_family);
    displayTable.insert_or_assign("sidebar_right", clean.display.sidebar_right);
    displayTable.insert_or_assign("sidebar_width", clean.display.sidebar_width);
    displayTable.insert_or_assign("s9_auto",clean.display.s9_auto);
    displayTable.insert_or_assign("s9_dbm", clean.display.s9_dbm);
    displayTable.insert_or_assign("show_sidebar", clean.display.show_sidebar);
    displayTable.insert_or_assign("show_bookmarks", clean.display.show_bookmarks);
    displayTable.insert_or_assign("color_trace", clean.display.color_trace);
    displayTable.insert_or_assign("show_band_plan", clean.display.show_band_plan);
    displayTable.insert_or_assign("power_offset_db", clean.display.power_offset_db);
    displayTable.insert_or_assign("calibrated_power", clean.display.calibrated_power);
    displayTable.insert_or_assign("device_curve", clean.display.device_curve);
    toml::array references;
    for (const auto& p : clean.display.calibration.references())
        references.push_back(toml::table{{"profile",p.profile}, {"gain_centidb",p.gainCentiDb}, {"hz",p.frequencyHz}, {"offset_db",p.offsetDb},
            {"reference_source",p.referenceSource},{"environment",p.environment},{"reference_channel",p.referenceChannel},
            {"measured_utc",p.measuredUtc},{"expires_utc",p.expiresUtc},{"samples",p.samples},{"sample_rate",p.sampleRate},
            {"loss_db",p.lossDb},{"uncertainty_db",p.uncertaintyDb},{"mean_power",p.meanPower},{"power_variance",p.variance}});
    displayTable.insert_or_assign("power_references",std::move(references));

    auto audioTable = section(root, "audio");
    audioTable.insert_or_assign("subtone", clean.audio.subtone);
    toml::table endpoints;
    for (int id=0; id<kMaxVfos; ++id) if (!clean.audio.vfoOutputs[id].empty()) endpoints.insert_or_assign(vfoName(id),clean.audio.vfoOutputs[id]);
    audioTable.insert_or_assign("vfo_outputs",std::move(endpoints));
    audioTable.insert_or_assign("monitor_route", clean.audio.monitor_route);
    audioTable.insert_or_assign("output_id", clean.audio.output_id);
    audioTable.insert_or_assign("volume", clean.audio.volume);
    audioTable.insert_or_assign("squelch_db", clean.audio.squelch_db);
    audioTable.insert_or_assign("snr_squelch", clean.audio.snr_squelch);
    audioTable.insert_or_assign("snr_threshold_db", clean.audio.snr_threshold_db);
    audioTable.insert_or_assign("squelch_enabled", clean.audio.squelch_enabled);
    audioTable.insert_or_assign("deemphasis", clean.audio.deemphasis);
    audioTable.insert_or_assign("muted", clean.audio.muted);
    audioTable.insert_or_assign("agc_enabled", clean.audio.agc_enabled);
    audioTable.insert_or_assign("plugins_enabled", clean.audio.plugins_enabled);
    audioTable.insert_or_assign("wfm_stereo", clean.audio.wfm_stereo);
    audioTable.insert_or_assign("rds_af_follow", clean.audio.rds_af_follow);
    audioTable.insert_or_assign("rds_enabled", clean.audio.rds_enabled);
    audioTable.insert_or_assign("deemphasis_us", clean.audio.deemphasis_us);
    audioTable.insert_or_assign("noise_blanker", clean.audio.noise_blanker);
    audioTable.insert_or_assign("noise_blanker_threshold", clean.audio.noise_blanker_threshold);
    audioTable.insert_or_assign("noise_reduction", clean.audio.noise_reduction);
    audioTable.insert_or_assign("noise_reduction_strength", clean.audio.noise_reduction_strength);
    audioTable.insert_or_assign("notch_enabled", clean.audio.notch_enabled);
    audioTable.insert_or_assign("notch_hz", clean.audio.notch_hz);
    audioTable.insert_or_assign("notch_width_hz", clean.audio.notch_width_hz);
    audioTable.insert_or_assign("agc_threshold_db", clean.audio.agc_threshold_db);
    audioTable.insert_or_assign("agc_decay_ms", clean.audio.agc_decay_ms);
    audioTable.insert_or_assign("agc_hang", clean.audio.agc_hang);
    audioTable.insert_or_assign("latency_ms", clean.audio.latency_ms);
    audioTable.insert_or_assign("unity_gain", clean.audio.unity_gain);
    audioTable.insert_or_assign("filter_custom", clean.audio.filter_custom);
    audioTable.insert_or_assign("filter_highpass_hz", clean.audio.filter_highpass_hz);
    audioTable.insert_or_assign("filter_lowpass_hz", clean.audio.filter_lowpass_hz);
    audioTable.insert_or_assign("output_filter", clean.audio.output_filter);
    audioTable.insert_or_assign("primary_mix", clean.audio.primary_mix);
    audioTable.insert_or_assign("primary_pan", clean.audio.primary_pan);
    audioTable.insert_or_assign("pan", clean.audio.pan);
    audioTable.insert_or_assign("noise_blanker_pulse_us", clean.audio.noise_blanker_pulse_us);
    audioTable.insert_or_assign("noise_blanker_window_ms", clean.audio.noise_blanker_window_ms);
    audioTable.insert_or_assign("audio_blanker", clean.audio.audio_blanker);
    audioTable.insert_or_assign("audio_blanker_threshold_db", clean.audio.audio_blanker_threshold_db);
    audioTable.insert_or_assign("audio_blanker_pulse_us", clean.audio.audio_blanker_pulse_us);
    audioTable.insert_or_assign("audio_blanker_window_ms", clean.audio.audio_blanker_window_ms);

    if (!clean.workspaceState.empty()) root.insert_or_assign("workspace_state", clean.workspaceState);
    else root.erase("workspace_state");
    auto plugins=section(root,"plugins");
    toml::array disabled;
    for (const auto& file:clean.disabledPlugins) disabled.push_back(file);
    plugins.insert_or_assign("disabled",std::move(disabled));
    root.insert_or_assign("plugins",std::move(plugins));
    auto keys = section(root, "shortcuts");
    for (const auto& [action, key] : clean.shortcuts) keys.insert_or_assign(action, key);
    root.insert_or_assign("shortcuts", std::move(keys));
    auto scanTable = section(root, "scan");
    scanTable.insert_or_assign("mode", clean.scan.mode);
    scanTable.insert_or_assign("dwell_ms", clean.scan.dwellMs);
    scanTable.insert_or_assign("hang_ms", clean.scan.hangMs);
    scanTable.insert_or_assign("hold_seconds", clean.scan.holdSeconds);
    scanTable.insert_or_assign("start_hz", clean.scan.startHz);
    scanTable.insert_or_assign("end_hz", clean.scan.endHz);
    scanTable.insert_or_assign("step_hz", clean.scan.stepHz);
    scanTable.insert_or_assign("record_on_hit", clean.scan.recordOnHit);
    scanTable.insert_or_assign("peak_skip", clean.scan.peakSkip);
    scanTable.insert_or_assign("auto_mode", clean.scan.autoMode);
    toml::array excluded;
    for (const auto hz : clean.scan.excludedHz) excluded.push_back(hz);
    scanTable.insert_or_assign("excluded_hz", std::move(excluded));
    root.insert_or_assign("scan", std::move(scanTable));
    auto recordingTable = section(root, "recording");
    recordingTable.insert_or_assign("segment_mb", clean.recording.segment_mb);
    recordingTable.insert_or_assign("audio_channels", clean.recording.audio_channels);
    recordingTable.insert_or_assign("iq_bits", clean.recording.iq_bits);
    recordingTable.insert_or_assign("audio_bits", clean.recording.audio_bits);
    recordingTable.insert_or_assign("iq_duration_seconds", clean.recording.iq_duration_seconds);
    recordingTable.insert_or_assign("on_squelch", clean.recording.on_squelch);
    recordingTable.insert_or_assign("audio_route", clean.recording.audio_route);
    recordingTable.insert_or_assign("sigmf", clean.recording.sigmf);
    recordingTable.insert_or_assign("daily_minute", clean.recording.daily_minute);
    recordingTable.insert_or_assign("daily_seconds", clean.recording.daily_seconds);
    recordingTable.insert_or_assign("pre_seconds", clean.recording.pre_seconds);
    recordingTable.insert_or_assign("udp_port", clean.recording.udp_port);
    recordingTable.insert_or_assign("daily_hz", clean.recording.daily_hz);
    recordingTable.insert_or_assign("daily_days", clean.recording.daily_days);
    recordingTable.insert_or_assign("daily_last_date", clean.recording.daily_last_date);
    recordingTable.insert_or_assign("once_start_ms",clean.recording.once_start_ms);
    recordingTable.insert_or_assign("once_end_ms",clean.recording.once_end_ms);
    recordingTable.insert_or_assign("once_hz",clean.recording.once_hz);
    recordingTable.insert_or_assign("once_id",clean.recording.once_id);
    recordingTable.insert_or_assign("daily_id",clean.recording.daily_id);
    recordingTable.insert_or_assign("daily_source",clean.recording.daily_source);
    toml::array jobs;
    for (const auto& j:clean.recording.jobs) jobs.push_back(toml::table{
        {"id",j.id},{"source",j.source},{"state",j.state},{"detail",j.detail},{"file",j.file},
        {"once",j.once},{"conflict",j.conflicted},{"hz",j.hz},{"start_ms",j.startMs},
        {"end_ms",j.endMs},{"started_ms",j.startedMs},{"changed_ms",j.changedMs}});
    recordingTable.insert_or_assign("jobs",std::move(jobs));
    recordingTable.insert_or_assign("write_metadata", clean.recording.write_metadata);

    auto writeChannel = [](toml::table table, const SecondaryVfoConfig& c) {
        table.insert_or_assign("enabled", c.enabled);
        table.insert_or_assign("frequency", c.frequency);
        table.insert_or_assign("mode", c.mode);
        table.insert_or_assign("bandwidth_hz", c.bandwidth_hz);
        table.insert_or_assign("volume", c.volume);
        table.insert_or_assign("pan", c.pan);
        table.insert_or_assign("subtone", c.subtone);
        table.insert_or_assign("squelch_enabled", c.squelch_enabled);
        table.insert_or_assign("squelch_db", c.squelch_db);
        table.insert_or_assign("snr_squelch", c.snr_squelch);
        table.insert_or_assign("snr_threshold_db", c.snr_threshold_db);
        return table;
    };
    auto secondaryTable = writeChannel(section(root, "secondary"), clean.secondary);
    auto channels = section(root, "vfos");
    for (int id = 2; id < kMaxVfos; ++id) {
        auto key = vfoName(id);
        if (clean.extraVfos.contains(id)) channels.insert_or_assign(key, writeChannel(section(channels, key), clean.auxiliary(id)));
        else channels.erase(key);
    }
    root.insert_or_assign("vfos", std::move(channels));
    auto rig = section(root, "rigctl");
    rig.insert_or_assign("host", clean.rig_host);
    rig.insert_or_assign("port", clean.rig_port);
    rig.insert_or_assign("client", clean.rig_client);
    root.insert_or_assign("rigctl", std::move(rig));

    toml::array bookmarkArray;
    for (const Bookmark& item : clean.bookmarks) {
        toml::table bookmark;
        bookmark.insert("name", item.name);
        bookmark.insert("frequency", item.frequency);
        bookmark.insert("mode", item.mode);
        bookmark.insert("bandwidth", item.bandwidth);
        bookmark.insert("group", item.group);
        bookmark.insert("offset_hz", item.offsetHz);
        bookmark.insert("favorite", item.favorite);
        bookmark.insert("show_on_spectrum", item.showOnSpectrum);
        bookmarkArray.push_back(std::move(bookmark));
    }
    root.insert_or_assign("schema_version", static_cast<std::int64_t>(kConfigSchemaVersion));
    root.insert_or_assign("source", std::move(sourceTable));
    root.insert_or_assign("demod", std::move(demodTable));
    root.insert_or_assign("display", std::move(displayTable));
    root.insert_or_assign("audio", std::move(audioTable));
    root.insert_or_assign("recording", std::move(recordingTable));
    root.insert_or_assign("secondary", std::move(secondaryTable));
    root.insert_or_assign("bookmarks", std::move(bookmarkArray));
    root.insert_or_assign("recording_directory", clean.recording_directory);
    auto catTable = section(root, "cat");
    catTable.insert_or_assign("port", clean.cat_port);
    root.insert_or_assign("cat", std::move(catTable));
    root.insert_or_assign("frequency_step", clean.frequency_step);
    root.insert_or_assign("demo_index", clean.demo_index);

    std::error_code filesystemError;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), filesystemError);
    }
    if (filesystemError) {
        message(error, filesystemError.message());
        return false;
    }
    // Serialize competing SDRX writers across processes. Compare the original
    // bytes, including comments, even on filesystems with coarse timestamps.
#ifdef _WIN32
    QLockFile lock(QString::fromStdWString(path.native())+".lock");
#else
    QLockFile lock(QString::fromStdString(path.native())+".lock");
#endif
    if (!lock.tryLock(0)) {
        message(error,"配置文件正被另一实例写入或不可写");
        return false;
    }
    if (revision_ && revision_->path==path) {
        const bool exists=std::filesystem::exists(path,filesystemError);
        if (filesystemError) { message(error,filesystemError.message()); return false; }
        bool same=exists==revision_->contents.has_value();
        if (same && exists) {
            const auto& old=*revision_->contents;
            same=std::filesystem::file_size(path,filesystemError)==old.size() && !filesystemError;
            if (same) {
                std::ifstream input(path,std::ios::binary);
                same=input && std::equal(old.begin(),old.end(),std::istreambuf_iterator<char>(input),
                                         std::istreambuf_iterator<char>()) && !input.bad();
            }
        }
        if (!same) {
            if (conflict) *conflict=true;
            message(error,"配置文件已被其他窗口或程序修改，已停止自动保存。请重新打开此配置以加载更新。");
            return false;
        }
    }
    std::ostringstream serialized;
    serialized << "# SDRX configuration\n" << root << '\n';
    const auto revision=std::make_shared<Revision>(path,std::move(serialized).str());
    static std::atomic<std::uint64_t> sequence{0};
    auto temporary = path;
    temporary += ".tmp." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())
                 + "." + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
    const auto cleanup = [&temporary]() {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    };
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            message(error, "无法写入临时配置文件");
            return false;
        }
        output << *revision->contents;
        output.flush();
        output.close();
        if (!output) {
            message(error, "配置文件写入失败");
            cleanup();
            return false;
        }
    }
    if (!replaceAtomically(temporary, path, error)) {
        cleanup();
        return false;
    }
    revision_=revision;
    return true;
}

} // namespace sdrx

