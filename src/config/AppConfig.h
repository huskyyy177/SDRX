#pragma once

#include "radio/RadioInput.h"
#include "config/PowerCalibration.h"
#include "core/AirspySettings.h"
#include "core/IfSettings.h"
#include "core/Vfo.h"
#include "core/TuningLimits.h"
#include "core/RtlTcpSettings.h"
#include "core/NetworkIqSettings.h"
#include "core/LocalIqSettings.h"
#include "core/SoapyFrontendSettings.h"
#include "core/RxBuffers.h"
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sdrx {

inline constexpr int kConfigSchemaVersion = 3;

struct SoapyProfileConfig {
    std::string device_args;
    double soapy_sample_rate = 0.0; // Zero inherits sample_rate from older profiles.
    SoapyFrontendSettings frontend;
    double device_gain = 20.0;
    double device_ppm = 0.0;
    bool hardware_agc = false;
    int direct_sampling = 0; // 0: quadrature, 1: direct I, 2: direct Q.
    bool rtl_agc = false;
    bool offset_tuning = false;
    bool bias_tee = false;
    bool frequency_shift_enabled = false;
    double frequency_shift_hz = 0.0;
    bool bitpack = false;
    unsigned decimation = 1;
    AirspySettings airspy;
};

struct SourceConfig : SoapyProfileConfig {
    std::string type = "demo";
    std::string demo_mode = "nfm";
    std::string wav_path;
    std::string file_type = "wav"; // Last file source, retained while using demo/hardware.
    double center_frequency = 100.0e6;
    double sample_rate = 240000.0;
    std::string soapyProfile = "soapy";
    std::map<std::string, SoapyProfileConfig> soapyProfiles;
    RxBufferProfiles rxBuffers;
    std::map<std::string, double> centers;
    bool remember_band_gain = false;
    std::map<std::string, double> bandGains;
    bool autoReconnect = false;
    RtlTcpSettings rtlTcp;
    radio::InputSettings kiwi{"127.0.0.1",8073,12000}, udp{}, remoteIq{"127.0.0.1",9090,240000};
    SpyServerSettings spyServer;
    RfspaceSettings rfspace;
    AudioIqSettings audioIq;
    AudioIqSettings funcube;
    AudioIqSettings funcubePlus{"", 192000, false, 0, 0};
    AorIqSettings aorIq;
    bool streamDeterminesRate() const { return type == "kiwi" || type == "remoteiq" || type == "spyserver" || (type == "aor_iq" && aorIq.sampleRate == 0); }
    bool remove_dc = false;
    bool iq_correction = false;
    bool invert_spectrum = false;
    bool demo_free_tuning = true;
    bool file_loop = true;
    int file_channel = 0, file_capture = -1;
    double raw_sample_rate = 240000.0;
    double raw_center_frequency = 100.0e6;
    std::string raw_format = "cf32_le";
};

struct DemodConfig {
    std::string mode = "NFM";
    double offset_hz = 25000.0;
    double bandwidth_hz = 12500.0;
    double cw_shift_hz = 700.0;
    bool multipath = false;
    bool anti_fading = false;
    bool lock_carrier = false;
    bool sticky_lock = false;
};

struct DisplayConfig {
    std::size_t fft_size = 4096;
    std::string window = "blackman-harris";
    double smoothing = 0.55; // Spectrum rise; legacy profiles used one value for both directions.
    double spectrum_decay = 0.55;
    bool gpu_fft = true;
    double fft_overlap_percent = 0.0;
    double spectrum_rate = 0.0; // Zero follows the incoming FFT cadence.
    double waterfall_attack = 0.0;
    double waterfall_decay = 0.0;
    int view = 0; // Both, spectrum, waterfall.
    int theme = 0; // Dark, light.
    std::string accent_color; // Empty follows the theme default.
    int fill_style = 1;
    int spectrum_colormap = 0;
    std::string spectrum_low = "#14243a";
    std::string spectrum_high = "#67dfcc";
    std::string waterfall_low = "#060b1b";
    std::string waterfall_high = "#ffa976";
    std::string marker_color = "#62d9c8";
    bool mark_peak = false;
    bool time_markers = false;
    double db_min = -120.0;
    double db_max = -10.0;
    bool waterfall_independent = false;
    double waterfall_db_min = -120.0, waterfall_db_max = -10.0;
    int colormap = 0;
    double zoom = 0.0; // Zero follows the overview span. Positive values are relative to the IQ rate.
    double view_offset_hz = 0.0;
    double split_fraction = kDefaultSplitFraction;
    bool peak_hold = false;
    double waterfall_rate = 0.0; // Zero writes one row per incoming frame.
    std::string language = "zh_CN";
    double ui_scale = 1.0;
    std::string font_family; // Empty selects the automatic UI font.
    bool show_sidebar = true, sidebar_right = false;
    int sidebar_width = 0; // Zero selects the adaptive layout.
    bool s9_auto = true;
    double s9_dbm = -73.0;
    bool show_bookmarks = true;
    bool color_trace = true;
    bool show_band_plan = true;
    double power_offset_db = 0.0;
    bool calibrated_power = false;
    bool device_curve = false;
    PowerCalibration calibration;
};

struct AudioConfig {
    std::string subtone;
    double primary_mix = 1.0, primary_pan = 0.0;
    double volume = 0.7;
    std::string monitor_route = "mix";
    std::string output_id = "";
    std::array<std::string,kMaxVfos> vfoOutputs;
    double squelch_db = -95.0;
    bool squelch_enabled = true;
    bool snr_squelch = false;
    double snr_threshold_db = 10.0;
    bool deemphasis = true;
    bool muted = false;
    bool agc_enabled = false;
    bool plugins_enabled = false;
    bool wfm_stereo = true;
    bool rds_enabled = false, rds_af_follow = false;
    double deemphasis_us = 75.0;
    bool noise_blanker = false;
    double noise_blanker_threshold = 8.0;
    bool noise_reduction = false;
    double noise_reduction_strength = 0.5;
    bool notch_enabled = false;
    double notch_hz = 1000.0;
    double notch_width_hz = 100.0;
    double agc_threshold_db = -50.0;
    double agc_decay_ms = 500.0;
    bool agc_hang = false;
    int latency_ms = 80;
    bool unity_gain = false;
    bool output_filter = false;
    bool filter_custom = false;
    double filter_highpass_hz = 180.0;
    double filter_lowpass_hz = 3300.0;
    double pan = 0.0;
    double noise_blanker_pulse_us = 12.0;
    double noise_blanker_window_ms = 2.0;
    bool audio_blanker = false;
    double audio_blanker_threshold_db = 16.0;
    double audio_blanker_pulse_us = 50.0;
    double audio_blanker_window_ms = 30.0;
};

struct ScanConfig {
    int mode = 0, dwellMs = 900, hangMs = 2700;
    double startHz = 99900000, endHz = 100100000, stepHz = 12500, holdSeconds = 10;
    bool recordOnHit = false, peakSkip = false, autoMode = false;
    std::set<std::int64_t> excludedHz;
};

// A bounded calendar ledger. Only the two explicitly selected IDs can run.
struct RecordingTask {
    std::string id, source, state, detail, file;
    std::int64_t startMs=0, endMs=0, changedMs=0, startedMs=0;
    double hz=0;
    bool once=false, conflicted=false;
};
struct RecordingConfig {
    bool sigmf = false;
    int daily_minute = -1, daily_seconds = 1800;
    int pre_seconds = 10, udp_port = 0, daily_days = 127;
    double daily_hz = 0;
    std::string daily_last_date;
    std::int64_t once_start_ms=0, once_end_ms=0;
    double once_hz=0;
    std::string daily_id, once_id, daily_source;
    std::vector<RecordingTask> jobs;
    bool on_squelch = false;
    int audio_channels = 2;
    int audio_bits = 32;
    int iq_bits = 32;
    int iq_duration_seconds = 0;
    int segment_mb = 0; // 0 keeps one file; otherwise split at this many MiB.
    std::string audio_route = "A";
    bool write_metadata = true;
};

struct SecondaryVfoConfig {
    std::string subtone;
    bool enabled = false;
    double frequency = 100050000.0;
    std::string mode = "NFM";
    double bandwidth_hz = 12500.0;
    double volume = 0.5, pan = 0.0;
    bool squelch_enabled = true, snr_squelch = false;
    double squelch_db = -95.0, snr_threshold_db = 10.0;
};

struct Bookmark {
    std::string name;
    double frequency = 100.0e6;
    std::string mode = "NFM";
    double bandwidth = 12500.0;
    std::string group;
    double offsetHz = 0.0;
    bool favorite = true;
    bool showOnSpectrum = true;

    double targetFrequency() const { return frequency + offsetHz; }
};

struct AppConfig {
    int schema_version = kConfigSchemaVersion;
    SourceConfig source;
    std::map<int,int> analysisInputs;
    double integrationSeconds = 15.0, snrIntervalSeconds = 1.0;
    DemodConfig demod;
    std::array<IfSettings, kMaxVfos> ifSettings;
    DisplayConfig display;
    AudioConfig audio;
    RecordingConfig recording;
    ScanConfig scan;
    std::string workspaceState; // Extra layout and effect state in named snapshots.
    std::vector<std::string> disabledPlugins;
    std::map<std::string, std::string> shortcuts;
    SecondaryVfoConfig secondary;
    std::map<int, SecondaryVfoConfig> extraVfos;
    std::string rig_host = "127.0.0.1";
    int rig_port = 4532;
    bool rig_client = false;
    const SecondaryVfoConfig& auxiliary(int id) const { return id == 1 ? secondary : extraVfos.at(id); }
    SecondaryVfoConfig& auxiliary(int id) { return id == 1 ? secondary : extraVfos.at(id); }
    bool hasVfo(int id) const { return id == 0 || (id == 1 ? secondary.enabled : extraVfos.contains(id)); }
    bool canRecordRoute(std::string_view route) const {
        if (route == "mix") return !recording.on_squelch && (secondary.enabled || !extraVfos.empty());
        return hasVfo(vfoId(route));
    }
    void normalizeAudioRoutes();
    std::vector<Bookmark> bookmarks;
    std::string recording_directory;
    std::string cat_port;
    double frequency_step = 1000.0;
    int demo_index = 0;
    // A failed or unsupported load must never overwrite the original file.
    bool writable = true;

    static AppConfig load(const std::filesystem::path& path, std::string* warning);
    bool save(const std::filesystem::path& path, std::string* error, bool* conflict=nullptr) const;
    // Saving a temporary copy must also advance the live profile's comparison point.
    void adoptFileRevision(const AppConfig& from) { revision_=from.revision_; }

private:
    void validate();
    // Preserve settings owned by extensions and later schema additions.
    std::string preserved_toml_;
    struct Revision {
        std::filesystem::path path;
        std::optional<std::string> contents;
    };
    mutable std::shared_ptr<const Revision> revision_;
};

} // namespace sdrx
