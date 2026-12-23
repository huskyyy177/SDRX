#include "app/UiText.h"
#include "app/AppController.h"
#include <QTimeZone>
#include "app/AppControllerUtils.h"
#include "ui/SpectrumItem.h"
#include "ui/Theme.h"

#include <QDir>

#include <cmath>

namespace sdrx {
using namespace controller_detail;

QString AppController::uiFontFamily() const { return qstr(config_.display.font_family); }

QVariantMap AppController::settings() const {
    const auto processing = inputProcessing();
    return {
        {"source.file_loop", config_.source.file_loop},
        {"source.sample_rate", requestedSampleRate()}, {"source.demo_free_tuning", config_.source.demo_free_tuning},
        {"source.direct_sampling", config_.source.direct_sampling}, {"source.rtl_agc", config_.source.rtl_agc},
        {"source.offset_tuning", config_.source.offset_tuning}, {"source.bias_tee", config_.source.bias_tee},
        {"source.frequency_shift_enabled", config_.source.frequency_shift_enabled}, {"source.frequency_shift_hz", config_.source.frequency_shift_hz},
        {"source.remove_dc", processing.removeDc}, {"source.iq_correction", processing.correction}, {"source.invert_spectrum", processing.invertSpectrum},
        {"source.raw_sample_rate", config_.source.raw_sample_rate}, {"source.raw_center_frequency", config_.source.raw_center_frequency},
        {"source.raw_format", qstr(config_.source.raw_format)}, {"demod.mode", qstr(config_.demod.mode)}, {"demod.bandwidth_hz", bandwidthHz()},
        {"demod.cw_shift_hz", config_.demod.cw_shift_hz}, {"demod.anti_fading", config_.demod.anti_fading}, {"demod.multipath", config_.demod.multipath},
        {"demod.lock_carrier", config_.demod.lock_carrier}, {"demod.sticky_lock", config_.demod.sticky_lock},
        {"source.remember_band_gain", config_.source.remember_band_gain},
        {"display.sidebar_right", config_.display.sidebar_right}, {"display.sidebar_width", config_.display.sidebar_width},
        {"display.s9_auto",config_.display.s9_auto},
        {"display.s9_dbm", config_.display.s9_dbm}, {"display.show_sidebar", config_.display.show_sidebar}, {"display.show_bookmarks", config_.display.show_bookmarks},
        {"display.color_trace", config_.display.color_trace},
        {"display.fill_style", config_.display.color_trace ? config_.display.fill_style : 0},
        {"display.spectrum_decay", config_.display.spectrum_decay},
        {"display.gpu_fft", config_.display.gpu_fft},
        {"display.fft_overlap_percent", config_.display.fft_overlap_percent},
        {"display.spectrum_rate", config_.display.spectrum_rate},
        {"display.waterfall_independent", config_.display.waterfall_independent},
        {"display.waterfall_db_min", config_.display.waterfall_db_min}, {"display.waterfall_db_max", config_.display.waterfall_db_max},
        {"display.waterfall_attack", config_.display.waterfall_attack},
        {"display.waterfall_decay", config_.display.waterfall_decay},
        {"display.view", config_.display.view},
        {"display.theme", config_.display.theme},
        {"display.accent_color", qstr(config_.display.accent_color)},
        {"display.spectrum_colormap", config_.display.spectrum_colormap},
        {"display.spectrum_low", qstr(config_.display.spectrum_low)},
        {"display.spectrum_high", qstr(config_.display.spectrum_high)},
        {"display.waterfall_low", qstr(config_.display.waterfall_low)},
        {"display.waterfall_high", qstr(config_.display.waterfall_high)},
        {"display.marker_color", qstr(config_.display.marker_color)},
        {"display.mark_peak", config_.display.mark_peak},
        {"display.time_markers", config_.display.time_markers},
        {"display.language", uiLanguage()}, {"display.ui_scale", uiScale()}, {"display.font_family", uiFontFamily()},
        {"display.show_band_plan", config_.display.show_band_plan},
        {"display.power_offset_db", config_.display.power_offset_db}, {"display.calibrated_power", config_.display.calibrated_power}, {"display.device_curve", config_.display.device_curve},
        {"display.fft_size", fftSize()}, {"display.window", qstr(config_.display.window)}, {"display.smoothing", smoothing()},
        {"display.db_min", dbMin()}, {"display.db_max", dbMax()}, {"display.colormap", colormap()},
        {"display.zoom", zoom()}, {"display.view_offset_hz", viewOffset()}, {"display.waterfall_rate", waterfallRate()},
        {"display.split_fraction", splitFraction()}, {"display.peak_hold", peakHold()},
        {"audio.subtone", qstr(activeVfo() ? config_.auxiliary(activeVfo()).subtone : config_.audio.subtone)},
        {"source.auto_reconnect", config_.source.autoReconnect},
        {"audio.monitor_route", qstr(config_.audio.monitor_route)},
        {"audio.vfo_output",qstr(config_.audio.vfoOutputs[activeVfo()])},
        {"audio.output_id", qstr(config_.audio.output_id)},
        {"audio.volume", volume()}, {"audio.squelch_db", squelchDb()}, {"audio.deemphasis", deemphasis()},
        {"audio.squelch_enabled", activeVfo() ? config_.auxiliary(activeVfo()).squelch_enabled : config_.audio.squelch_enabled},
        {"audio.snr_squelch", activeVfo() ? config_.auxiliary(activeVfo()).snr_squelch : config_.audio.snr_squelch},
        {"audio.snr_threshold_db", activeVfo() ? config_.auxiliary(activeVfo()).snr_threshold_db : config_.audio.snr_threshold_db},
        {"recording.on_squelch", config_.recording.on_squelch},
        {"audio.muted", muted()}, {"audio.agc_enabled", agcEnabled()}, {"audio.plugins_enabled", config_.audio.plugins_enabled},
        {"audio.agc_threshold_db", config_.audio.agc_threshold_db},
        {"audio.agc_decay_ms", config_.audio.agc_decay_ms},
        {"audio.agc_hang", config_.audio.agc_hang},
        {"audio.latency_ms", config_.audio.latency_ms},
        {"audio.unity_gain", config_.audio.unity_gain},
        {"audio.output_filter", config_.audio.output_filter}, {"audio.filter_custom", config_.audio.filter_custom},
        {"audio.filter_highpass_hz", config_.audio.filter_highpass_hz}, {"audio.filter_lowpass_hz", config_.audio.filter_lowpass_hz},
        {"audio.pan", config_.audio.pan},
        {"audio.noise_blanker_pulse_us", config_.audio.noise_blanker_pulse_us},
        {"audio.noise_blanker_window_ms", config_.audio.noise_blanker_window_ms},
        {"audio.audio_blanker", config_.audio.audio_blanker},
        {"audio.audio_blanker_threshold_db", config_.audio.audio_blanker_threshold_db},
        {"audio.audio_blanker_pulse_us", config_.audio.audio_blanker_pulse_us},
        {"audio.audio_blanker_window_ms", config_.audio.audio_blanker_window_ms},
        {"audio.wfm_stereo", config_.audio.wfm_stereo}, {"audio.deemphasis_us", config_.audio.deemphasis_us},
        {"audio.noise_blanker", config_.audio.noise_blanker}, {"audio.noise_blanker_threshold", config_.audio.noise_blanker_threshold},
        {"audio.noise_reduction", config_.audio.noise_reduction}, {"audio.noise_reduction_strength", config_.audio.noise_reduction_strength},
        {"audio.notch_enabled", config_.audio.notch_enabled}, {"audio.notch_hz", config_.audio.notch_hz},
        {"audio.notch_width_hz", config_.audio.notch_width_hz}, {"audio.rds_enabled", config_.audio.rds_enabled}, {"audio.rds_af_follow", config_.audio.rds_af_follow},
        {"recording_directory", recordingDirectory()}, {"recording.segment_mb", config_.recording.segment_mb},
        {"recording.audio_channels", config_.recording.audio_channels},
        {"recording.iq_bits", config_.recording.iq_bits}, {"recording.audio_bits", config_.recording.audio_bits},
        {"recording.iq_duration_seconds", config_.recording.iq_duration_seconds},
        {"recording.audio_route", qstr(config_.recording.audio_route)},
        {"recording.sigmf", config_.recording.sigmf}, {"recording.daily_minute",config_.recording.daily_minute},
        {"recording.daily_seconds",config_.recording.daily_seconds},
        {"recording.pre_seconds",config_.recording.pre_seconds}, {"decoder.udp_port",config_.recording.udp_port},
        {"recording.daily_hz",config_.recording.daily_hz}, {"recording.daily_days",config_.recording.daily_days},
        {"recording.jobs",recordingJobs()}, {"recording.overlap",scheduleOverlap()},
        {"recording.once_hz",config_.recording.once_hz},
        {"recording.once_start",config_.recording.once_start_ms ? QDateTime::fromMSecsSinceEpoch(config_.recording.once_start_ms,QTimeZone::UTC).toString(Qt::ISODate) : QString{}},
        {"recording.once_end",config_.recording.once_end_ms ? QDateTime::fromMSecsSinceEpoch(config_.recording.once_end_ms,QTimeZone::UTC).toString(Qt::ISODate) : QString{}},
        {"recording.write_metadata", config_.recording.write_metadata},
        {"secondary.enabled", config_.secondary.enabled}, {"secondary.frequency", config_.secondary.frequency},
        {"secondary.mode", qstr(config_.secondary.mode)}, {"secondary.bandwidth_hz", config_.secondary.bandwidth_hz},
        {"secondary.volume", config_.secondary.volume}
    };
}

bool AppController::setSetting(const QString& key, const QVariant& value) {
    bool numberOk = false;
    const double number = value.toDouble(&numberOk);
    const auto within = [&](double minimum, double maximum) { return numberOk && std::isfinite(number) && number >= minimum && number <= maximum; };
    const auto invalid = [&] { emit errorOccurred(uiText("设置值无效：%1").arg(key)); return false; };
    const auto boolean = [&] { return numberOk ? number != 0.0 : value.toBool(); };
    static const QStringList booleanKeys{"display.gpu_fft","source.demo_free_tuning","source.file_loop","audio.filter_custom","display.waterfall_independent","display.show_band_plan","display.calibrated_power","display.device_curve","display.peak_hold",
        "source.auto_reconnect","source.remember_band_gain","display.sidebar_right","display.show_sidebar","display.show_bookmarks","display.color_trace","display.s9_auto","display.mark_peak","display.time_markers",
        "source.rtl_agc","source.offset_tuning","source.bias_tee","source.frequency_shift_enabled","source.remove_dc","source.iq_correction","source.invert_spectrum",
        "audio.squelch_enabled","audio.snr_squelch","recording.on_squelch","demod.multipath","demod.anti_fading","demod.lock_carrier","demod.sticky_lock",
        "audio.deemphasis","audio.muted","audio.agc_enabled","audio.plugins_enabled","audio.wfm_stereo","audio.noise_blanker","audio.noise_reduction",
        "audio.agc_hang","audio.unity_gain","audio.output_filter","audio.audio_blanker",
        "audio.notch_enabled","audio.rds_enabled","audio.rds_af_follow","recording.write_metadata","recording.sigmf","secondary.enabled"};
    if (booleanKeys.contains(key) && value.metaType().id()!=QMetaType::Bool
        && !(numberOk && (number==0.0 || number==1.0))) return invalid();
    if (key == "source.sample_rate") { if (!within(24000, kMaxSourceSampleRate)) return invalid(); setRequestedSampleRate(number); return std::abs(requestedSampleRate()-number)<0.5; }
    if (key == "source.direct_sampling" || key == "source.rtl_agc" || key == "source.offset_tuning" || key == "source.bias_tee") {
        const bool direct = key == "source.direct_sampling";
        if (direct && (!within(0,2) || number != std::floor(number))) return invalid();
        const bool supported = direct ? directSamplingSupported() : key == "source.rtl_agc" ? rtlAgcSupported()
            : key == "source.offset_tuning" ? offsetTuningSupported() : biasTeeSupported();
        if (sourceIndex() != 2 || !engine_ || !supported) {
            emit errorOccurred(uiText("当前设备未声明支持此硬件选项")); return false;
        }
        const std::string option = direct ? "direct_samp" : key == "source.rtl_agc" ? "rtl_agc"
            : key == "source.offset_tuning" ? "offset_tune" : "biastee";
        return finishDeviceChange(engine_->setDeviceOption(option,
            direct ? std::to_string(static_cast<int>(number)) : boolean() ? "true" : "false"));
    }
    if (key == "source.frequency_shift_enabled" || key == "source.frequency_shift_hz") {
        if (sourceId() == "airspy" && config_.source.airspy.spyVerter) {
            emit errorOccurred(uiText("请先关闭 SpyVerter 模式再设置变频器偏移"));
            return false;
        }
        if (key.endsWith("_hz") && !within(-9999999999.0,9999999999.0)) return invalid();
        const bool enabled = key.endsWith("_enabled") ? boolean() : config_.source.frequency_shift_enabled;
        const double shift = key.endsWith("_hz") ? number : config_.source.frequency_shift_hz;
        if (sourceIndex() == 2 && engine_ && !engine_->setFrequencyShift(enabled ? shift : 0.0)) {
            lastReportedEngineError_ = uiText(engine_->lastError().c_str());
            emit errorOccurred(uiText("频率偏移设置失败：%1").arg(lastReportedEngineError_)); return false;
        }
        config_.source.frequency_shift_enabled = enabled; config_.source.frequency_shift_hz = shift;
        if (sourceIndex() == 2 && engine_) {
            config_.source.center_frequency = engine_->sourceInfo().centerFrequency;
            applyDemodParams();
            if (spectrumItem_) spectrumItem_->clearHistory();
            emit tuningChanged();
        }
        emit settingsChanged(); scheduleSave(); return true;
    }
    if (key == "source.iq_correction" || key == "source.remove_dc" || key == "source.invert_spectrum") {
        auto processing = inputProcessing();
        if (key == "source.iq_correction") processing.correction = boolean();
        else if (key == "source.remove_dc") processing.removeDc = boolean();
        else processing.invertSpectrum = boolean();
        return setInputProcessing(processing);
    }
    if (key == "source.auto_reconnect") {
        config_.source.autoReconnect=boolean(); if (!boolean()) { retryTimer_.stop(); reconnectWanted_=false; }
        else reconnectWanted_=networkSource() && running();
        scheduleSave(); emit settingsChanged(); emit statsChanged(); return true;
    }
    if (key == "source.file_loop") {
        if (sourceIndex() == 1 && engine_ && !engine_->setPlaybackLoop(boolean())) return invalid();
        config_.source.file_loop = boolean(); emit settingsChanged(); scheduleSave(); return true;
    }
    if (key == "source.demo_free_tuning") { config_.source.demo_free_tuning = boolean(); emit tuningChanged(); scheduleSave(); return true; }
    if (key == "demod.mode") { if (!demodModes().contains(value.toString())) return invalid(); selectMode(value.toString()); return true; }
    if (key == "demod.bandwidth_hz") { if (!within(minimumBandwidth(config_.demod.mode,tuningLimitRate()), maxBandwidthHz())) return invalid(); setBandwidthHz(number); return true; }
    if (key == "audio.volume") { if (!within(0,1)) return invalid(); setVolume(number); return true; }
    if (key == "audio.squelch_db") { if (!within(-140,0)) return invalid(); setSquelchDb(number); return true; }
    if (key == "audio.deemphasis") { setDeemphasis(boolean()); return true; }
    if (key == "audio.muted") { setMuted(boolean()); return true; }
    if (key == "audio.agc_enabled") { setAgcEnabled(boolean()); return true; }
    if (key == "audio.plugins_enabled") {
        config_.audio.plugins_enabled = boolean();
        if (engine_) engine_->setPluginsEnabled(config_.audio.plugins_enabled);
        emit audioChanged();
        scheduleSave();
        return true;
    }
    if (key == "display.fft_size") { if (!within(kMinDisplayFftSize, kMaxFftSize)) return invalid(); setFftSize(qRound(number)); return true; }
    if (key == "display.smoothing") { if (!within(0,.95)) return invalid(); setSmoothing(number); return true; }
    if (key == "display.db_min") { if (!within(-200,dbMax()-10)) return invalid(); setDbMin(number); return true; }
    if (key == "display.db_max") { if (!within(dbMin()+10,20)) return invalid(); setDbMax(number); return true; }
    if (key == "display.colormap") { if (!within(0,5)) return invalid(); setColormap(qRound(number)); return true; }
    if (key == "display.zoom") { if (!within(minimumZoom(), maximumZoom())) return invalid(); setZoom(number); return true; }
    if (key == "display.view_offset_hz") {
        const double limit = std::max(tuningLimitRate() * 0.5, spectrumPanLimit(sampleRate(), zoom()));
        if (!within(-limit, limit)) return invalid();
        setViewOffset(number); return true;
    }
    if (key == "display.waterfall_rate") {
        if (!within(0, kMaxDisplayRefreshRate) || (number > 0 && number < 1)) return invalid();
        setWaterfallRate(number);
        return true;
    }
    if (key == "display.split_fraction") { if (!within(kMinSplitFraction,kMaxSplitFraction)) return invalid(); setSplitFraction(number); return true; }
    if (key == "display.peak_hold") { setPeakHold(boolean()); return true; }
    if (key == "demod.cw_shift_hz") { if (!within(100,3000)) return invalid(); config_.demod.cw_shift_hz = number; }
    else if (key == "demod.multipath") config_.demod.multipath = boolean();
    else if (key == "demod.anti_fading") config_.demod.anti_fading = boolean();
    else if (key == "demod.lock_carrier") config_.demod.lock_carrier = boolean();
    else if (key == "demod.sticky_lock") config_.demod.sticky_lock = boolean();
    else if (key == "audio.subtone") {
        const auto spec=value.toString().trimmed().toUpper();
        const auto text=(spec=="OFF" ? QString{} : spec).toStdString();
        if (!Subtone::parse(text)) return invalid();
        (activeVfo() ? config_.auxiliary(activeVfo()).subtone : config_.audio.subtone)=text;
    }
    else if (key == "audio.squelch_enabled") (activeVfo() ? config_.auxiliary(activeVfo()).squelch_enabled : config_.audio.squelch_enabled) = boolean();
    else if (key == "audio.snr_squelch") (activeVfo() ? config_.auxiliary(activeVfo()).snr_squelch : config_.audio.snr_squelch) = boolean();
    else if (key == "audio.snr_threshold_db") {
        if (!within(0,60)) return invalid();
        (activeVfo() ? config_.auxiliary(activeVfo()).snr_threshold_db : config_.audio.snr_threshold_db) = number;
    }
    else if (key == "recording.on_squelch") {
        if (recordingAudio()) return invalid();
        config_.recording.on_squelch = boolean();
        if (boolean() && config_.recording.audio_route == "mix") config_.recording.audio_route = vfoName(activeVfo());
    }
    else if (key == "display.language") {
        const auto code = value.toString();
        if (code != "zh_CN" && code != "en") return invalid();
        if (code == uiLanguage()) return true;
        config_.display.language = code.toStdString(); emit languageChanged();
        emit localizedModelsChanged(); emit sourceChanged(); emit bandPlanChanged();
        emit devicesChanged(); emit scanningChanged(); emit recordingChanged(); emit statsChanged();
    }
    else if (key == "display.ui_scale") { if (!within(1,1.5)) return invalid(); config_.display.ui_scale = number; }
    else if (key == "display.font_family") {
        if (value.metaType().id() != QMetaType::QString) return invalid();
        const auto requested = value.toString();
        const auto family = Theme::installedFontFamily(requested);
        if (!requested.isEmpty() && family.isEmpty()) {
            emit errorOccurred(uiText("所选字体未安装，请选择列表中的字体或恢复自动字体"));
            return false;
        }
        config_.display.font_family = family.toStdString();
    }
    else if (key == "display.show_sidebar") config_.display.show_sidebar = boolean();
    else if (key == "display.show_bookmarks") config_.display.show_bookmarks = boolean();
    else if (key == "display.color_trace") config_.display.color_trace = boolean();
    else if (key == "display.fill_style") {
        if (!within(0, 3) || std::floor(number) != number) return invalid();
        config_.display.color_trace = number != 0;
        if (number != 0) config_.display.fill_style = static_cast<int>(number);
    }
    else if (key == "display.view" || key == "display.theme" || key == "display.spectrum_colormap") {
        if (!within(0, key == "display.spectrum_colormap" ? 5 : key == "display.theme" ? 1 : 2) || std::floor(number) != number) return invalid();
        const auto index = static_cast<int>(number);
        if (key == "display.view") { config_.display.view = index; spectrumTimer_.start(); }
        else if (key == "display.theme") config_.display.theme = index;
        else config_.display.spectrum_colormap = index;
    }
    else if (key == "display.accent_color") {
        const auto requested = value.toString().trimmed();
        const QColor color(requested);
        if (!requested.isEmpty() && !color.isValid()) return invalid();
        config_.display.accent_color = requested.isEmpty() ? std::string{} : color.name().toStdString();
    }
    else if (key == "display.mark_peak") config_.display.mark_peak = boolean();
    else if (key == "display.time_markers") config_.display.time_markers = boolean();
    else if (key == "display.gpu_fft") { config_.display.gpu_fft = boolean(); spectrumTimer_.start(); }
    else if (key == "display.fft_overlap_percent") {
        if (!within(0, kMaxFftOverlapPercent)) return invalid();
        config_.display.fft_overlap_percent = number;
        spectrumTimer_.start();
    }
    else if (key == "display.spectrum_rate") {
        if (!within(0, kMaxDisplayRefreshRate) || (number > 0 && number < 1)) return invalid();
        config_.display.spectrum_rate = number; spectrumTimer_.start();
    }
    else if (key == "display.spectrum_decay" || key == "display.waterfall_attack" || key == "display.waterfall_decay") {
        if (!within(0, .95)) return invalid();
        if (key == "display.spectrum_decay") { config_.display.spectrum_decay = number; spectrumTimer_.start(); }
        else if (key == "display.waterfall_attack") config_.display.waterfall_attack = number;
        else config_.display.waterfall_decay = number;
    }
    else if (key == "display.marker_color" || key == "display.spectrum_low" || key == "display.spectrum_high"
             || key == "display.waterfall_low" || key == "display.waterfall_high") {
        const QColor color(value.toString());
        if (!color.isValid()) return invalid();
        const auto rgb = color.name(QColor::HexRgb).toStdString();
        if (key == "display.marker_color") config_.display.marker_color = rgb;
        else if (key == "display.spectrum_low") { config_.display.spectrum_low = rgb; config_.display.spectrum_colormap = 5; }
        else if (key == "display.spectrum_high") { config_.display.spectrum_high = rgb; config_.display.spectrum_colormap = 5; }
        else if (key == "display.waterfall_low") { config_.display.waterfall_low = rgb; config_.display.colormap = 5; }
        else { config_.display.waterfall_high = rgb; config_.display.colormap = 5; }
    }
    else if (key == "source.remember_band_gain") {
        config_.source.remember_band_gain = boolean();
        if (boolean()) rememberBandGain();
    }
    else if (key == "display.sidebar_right") config_.display.sidebar_right = boolean();
    else if (key == "display.sidebar_width") {
        if (number != 0 && !within(245,600)) return invalid();
        if (!numberOk) return invalid();
        config_.display.sidebar_width = qRound(number);
    }
    else if (key == "display.s9_auto") config_.display.s9_auto=boolean();
    else if (key == "display.s9_dbm") { if (!within(-140,0)) return invalid(); config_.display.s9_dbm = number; }
    else if (key == "display.show_band_plan") config_.display.show_band_plan = boolean();
    else if (key == "display.power_offset_db") { if (!within(-150,150)) return invalid(); config_.display.power_offset_db = number; }
    else if (key == "display.waterfall_independent") config_.display.waterfall_independent = boolean();
    else if (key == "display.waterfall_db_min") {
        if (!within(-200.0, config_.display.waterfall_db_max - 10.0)) return invalid();
        config_.display.waterfall_db_min = number;
    }
    else if (key == "display.waterfall_db_max") {
        if (!within(config_.display.waterfall_db_min + 10.0, 20.0)) return invalid();
        config_.display.waterfall_db_max = number;
    }
    else if (key == "display.device_curve") config_.display.device_curve = boolean();
    else if (key == "display.calibrated_power") config_.display.calibrated_power = boolean();
    else if (key == "display.window") {
        const QString window = value.toString();
        if (!QStringList{"hann", "hamming", "blackman-harris", "rectangular", "blackman", "flat-top", "nuttall"}.contains(window)) return invalid();
        config_.display.window = window.toStdString(); spectrumTimer_.start();
    }
    else if (key == "audio.wfm_stereo") config_.audio.wfm_stereo = boolean();
    else if (key == "audio.deemphasis_us") { if (!within(50,75) || (number != 50 && number != 75)) return invalid(); config_.audio.deemphasis_us = number; }
    else if (key == "audio.agc_threshold_db") {
        if (!within(-100.0, 0.0)) return invalid();
        config_.audio.agc_threshold_db = number;
    }
    else if (key == "audio.agc_decay_ms") {
        if (!within(20.0, 5000.0)) return invalid();
        config_.audio.agc_decay_ms = number;
    }
    else if (key == "audio.agc_hang") config_.audio.agc_hang = boolean();
    else if (key == "audio.latency_ms") {
        if (!within(20, 250) || std::floor(number) != number) return invalid();
        config_.audio.latency_ms = static_cast<int>(number);
    }
    else if (key == "audio.unity_gain") config_.audio.unity_gain = boolean();
    else if (key == "audio.filter_custom") config_.audio.filter_custom = boolean();
    else if (key == "audio.filter_highpass_hz") {
        if (!within(20, 19999) || number >= config_.audio.filter_lowpass_hz) return invalid();
        config_.audio.filter_highpass_hz = number;
    }
    else if (key == "audio.filter_lowpass_hz") {
        if (!within(21, 20000) || number <= config_.audio.filter_highpass_hz) return invalid();
        config_.audio.filter_lowpass_hz = number;
    }
    else if (key == "audio.output_filter") config_.audio.output_filter = boolean();
    else if (key == "audio.pan") {
        if (!within(-1.0, 1.0)) return invalid();
        config_.audio.pan = number;
    }
    else if (key == "audio.noise_blanker_pulse_us") {
        if (!within(1.0, 500.0)) return invalid();
        config_.audio.noise_blanker_pulse_us = number;
    }
    else if (key == "audio.noise_blanker_window_ms") {
        if (!within(1.0, 250.0)) return invalid();
        config_.audio.noise_blanker_window_ms = number;
    }
    else if (key == "audio.audio_blanker") config_.audio.audio_blanker = boolean();
    else if (key == "audio.audio_blanker_threshold_db") {
        if (!within(1.0, 29.5)) return invalid();
        config_.audio.audio_blanker_threshold_db = number;
    }
    else if (key == "audio.audio_blanker_pulse_us") {
        if (!within(1.0, 500.0)) return invalid();
        config_.audio.audio_blanker_pulse_us = number;
    }
    else if (key == "audio.audio_blanker_window_ms") {
        if (!within(1.0, 250.0)) return invalid();
        config_.audio.audio_blanker_window_ms = number;
    }
    else if (key == "audio.noise_blanker") config_.audio.noise_blanker = boolean();
    else if (key == "audio.noise_blanker_threshold") { if (!within(2,30)) return invalid(); config_.audio.noise_blanker_threshold = number; }
    else if (key == "audio.noise_reduction") config_.audio.noise_reduction = boolean();
    else if (key == "audio.noise_reduction_strength") { if (!within(0,1)) return invalid(); config_.audio.noise_reduction_strength = number; }
    else if (key == "audio.notch_enabled") config_.audio.notch_enabled = boolean();
    else if (key == "audio.notch_hz") { if (!within(50,15000)) return invalid(); config_.audio.notch_hz = number; }
    else if (key == "audio.notch_width_hz") { if (!within(10,2000)) return invalid(); config_.audio.notch_width_hz = number; }
    else if (key == "audio.rds_af_follow") config_.audio.rds_af_follow = boolean();
    else if (key == "audio.rds_enabled") config_.audio.rds_enabled = boolean();
    else if (key == "recording_directory") {
        const QString directory = QDir::cleanPath(value.toString().trimmed());
        if (directory.isEmpty() || !QDir::isAbsolutePath(directory)) return invalid();
        config_.recording_directory = directory.toStdString();
    }
    else if (key == "audio.output_id" || key == "audio.vfo_output") {
        const bool direct=key=="audio.vfo_output";
        auto& saved=direct ? config_.audio.vfoOutputs[activeVfo()] : config_.audio.output_id;
        const QString id = value.toString();
        if (id == qstr(saved)) return true;
        if (running_) { emit errorOccurred(uiText("请先停止接收再切换输出设备")); return false; }
        if (!id.isEmpty()) {
            refreshAudioOutputs();
            const auto found = std::any_of(audioOutputs_.begin(), audioOutputs_.end(), [&](const QVariant& device) {
                return device.toMap().value("id").toString() == id;
            });
            if (!found) { emit errorOccurred(uiText("所选输出已不可用，请刷新后重新选择")); return false; }
        }
        saved = id.toStdString();
        if (engine_ && direct) engine_->setVfoOutput(activeVfo(),saved);
        else if (engine_) engine_->setAudioDevice(saved);
    }
    else if (key == "recording.audio_route" || key == "audio.monitor_route") {
        const auto route = value.toString().toStdString();
        if (route != "mix" && !config_.hasVfo(vfoId(route))) return invalid();
        if (key == "recording.audio_route") {
            if (recordingAudio()) { emit errorOccurred(uiText("请先结束当前音频录制再换路")); return false; }
            if (config_.recording.on_squelch && route == "mix") { emit errorOccurred(uiText("按静噪录制请选择单个 VFO")); return false; }
            if (!config_.canRecordRoute(route)) return invalid();
            config_.recording.audio_route = route;
        } else {
            config_.audio.monitor_route = route;
            if (engine_) engine_->setMonitorRoute(audioRoute(route));
        }
    }
    else if (key == "recording.audio_channels" || key == "recording.audio_bits") {
        if (recordingAudio()) return invalid();
        if (key == "recording.audio_channels" && within(1, 2) && (number == 1 || number == 2))
            config_.recording.audio_channels = static_cast<int>(number);
        else if (key == "recording.audio_bits" && numberOk && (number == 8 || number == 16 || number == 32))
            config_.recording.audio_bits = static_cast<int>(number);
        else return invalid();
    }
    else if (key == "recording.iq_bits") {
        if (recordingIq() || !numberOk || (number != 8 && number != 16 && number != 32)) return invalid();
        config_.recording.iq_bits = static_cast<int>(number);
    }
    else if (key == "recording.iq_duration_seconds") {
        if (!within(0, 86400) || std::floor(number) != number) return invalid();
        config_.recording.iq_duration_seconds = static_cast<int>(number);
    }
    else if (key == "recording.pre_seconds") { if (!within(0,30) || std::floor(number)!=number) return invalid(); config_.recording.pre_seconds=int(number); }
    else if (key == "recording.segment_mb") { if (!within(0,16384) || std::floor(number)!=number) return invalid(); config_.recording.segment_mb = static_cast<int>(number); }
    else if (key == "recording.sigmf" && !recordingIq()) config_.recording.sigmf = boolean();
    else if (key == "recording.write_metadata") config_.recording.write_metadata = boolean();
    else if (key == "source.raw_sample_rate") { if (!within(24000,kMaxSourceSampleRate)) return invalid(); config_.source.raw_sample_rate = number; }
    else if (key == "source.raw_center_frequency") { if (!within(1,9999999999.0)) return invalid(); config_.source.raw_center_frequency = number; }
    else if (key == "source.raw_format") {
        if (!iqFormat(value.toString().toStdString())) return invalid();
        config_.source.raw_format = value.toString().toStdString();
    }
    else if (activeVfo() == 0 && (key == "vfo.volume" || key == "vfo.pan")) {
        if (key == "vfo.volume" && within(0,1)) config_.audio.primary_mix = number;
        else if (key == "vfo.pan" && within(-1,1)) config_.audio.primary_pan = number;
        else return invalid();
        if (engine_) engine_->setPrimaryMix(config_.audio.primary_mix, config_.audio.primary_pan);
    }
    else if (key.startsWith("secondary.") || key.startsWith("vfo.")) {
        const int id = key.startsWith("vfo.") ? activeVfo() : 1;
        if (!id) return invalid();
        const auto field = key.section('.', 1);
        auto& c = config_.auxiliary(id);
        const auto previous = c;
        if (field == "enabled" && id == 1) c.enabled = boolean();
        else if (field == "frequency") { if (!within(1,9999999999.0)) return invalid(); c.frequency = number; }
        else if (field == "mode") { if (!demodModes().contains(value.toString())) return invalid(); c.mode = value.toString().toStdString(); }
        else if (field == "bandwidth_hz") { if (!within(minimumBandwidth(c.mode,tuningLimitRate()),maxBandwidthHz())) return invalid(); c.bandwidth_hz = number; }
        else if (field == "volume") { if (!within(0,1)) return invalid(); c.volume = number; }
        else if (field == "pan") { if (!within(-1,1)) return invalid(); c.pan = number; }
        else return invalid();
        c.bandwidth_hz = std::clamp(c.bandwidth_hz,
            std::min(minimumBandwidth(c.mode), tuningLimitRate()*.4), maxBandwidthHz());
        if (field == "enabled" && c.enabled && !previous.enabled) {
            const auto [low, high] = tuningRange(tuningLimitRate(), c.bandwidth_hz, c.mode);
            const double offset = c.frequency-centerFrequency();
            if (offset < low || offset > high)
                c.frequency = centerFrequency()+std::clamp(tunedOffset(), low, high);
        }
        if (!applyChannel(id, true)) { c = previous; return false; }
        if (previous.enabled != c.enabled) ++notchRevision_;
        if (previous.enabled && !c.enabled) {
            std::erase_if(config_.analysisInputs, [id](const auto& route) { return route.first == id || route.second == id; });
            clearChannelEffect(id); updateAudioRoutesAfterRemoval(); refreshStats(); }
    }
    else return invalid();
    if (key.startsWith("demod.")) { applyDemodParams(); emit demodChanged(); }
    if (key.startsWith("audio.")) {
        if (engine_) {
            engine_->setAudioLatency(config_.audio.latency_ms);
            engine_->setMonitorBalance(config_.audio.pan);
        }
        if (key != "audio.latency_ms") applyDemodParams();
        emit audioChanged();
    }
    if (key.startsWith("display.")) { applyDisplaySettings(); emit displayChanged(); }
    if (key.startsWith("recording.")) applyRecordingOptions();
    emit settingsChanged(); scheduleSave(); return true;
}

} // namespace sdrx
