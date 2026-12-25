#include "core/SoapySource.h"
#include "dsp/ReferenceCanceller.h"
#include "core/CoherentCapture.h"
#include "core/AirspyGainTable.h"
#include "dsp/DspUtil.h"
#include "dsp/Fir.h"

#include <bit>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <charconv>
#include <cctype>
#include <numeric>
#include <exception>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <spdlog/spdlog.h>

#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
#include <SoapySDR/Constants.h>
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.hpp>
#include <SoapySDR/Types.hpp>
#endif

namespace sdrx {
namespace {
constexpr const char* kUnavailable =
    "此构建未包含 SoapySDR。请安装 SoapySDR 与对应设备驱动后重新构建；当前没有硬件接收源。";

bool validFrequency(double hz) { return std::isfinite(hz) && hz >= 0.0 && hz <= 100.0e9; }

bool approximatelyEqual(double left, double right) {
    return std::abs(left - right) <= std::max({1.0, std::abs(left), std::abs(right)}) * 1.0e-9;
}

bool containsValue(const SoapyValueRange& range, double value) {
    if (value < range.minimum && !approximatelyEqual(value, range.minimum)) return false;
    if (value > range.maximum && !approximatelyEqual(value, range.maximum)) return false;
    if (range.step <= 0.0) return true;
    const double steps = (value - range.minimum) / range.step;
    return approximatelyEqual(value, range.minimum + std::round(steps) * range.step);
}

bool supportsValue(double value, const std::vector<double>& presets, const std::vector<SoapyValueRange>& ranges) {
    if (!ranges.empty())
        return std::any_of(ranges.begin(), ranges.end(), [value](const auto& range) { return containsValue(range, value); });
    return std::any_of(presets.begin(), presets.end(), [value](double preset) { return approximatelyEqual(value, preset); });
}

#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
std::string valueOr(const SoapySDR::Kwargs& values, const std::string& key, const std::string& fallback = {}) {
    const auto found = values.find(key);
    return found != values.end() && !found->second.empty() ? found->second : fallback;
}

bool rtlDriver(std::string_view key) {
    // The factory registers "rtlsdr" but SoapyRTLSDR 0.3.4 returns "RTLSDR".
    // Preserve the original key in the device identity used for calibration.
    return key == "RTLSDR" || key == "rtlsdr";
}

std::string lowerKey(std::string s) {
    for (auto& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

int positiveArgument(const std::string& value) {
    int number = 0;
    const auto end = value.data() + value.size();
    const auto [ptr, ec] = std::from_chars(value.data(), end, number);
    return ec == std::errc{} && ptr == end && number > 0 ? number : 0;
}

RxBufferField bufferField(const SoapySDR::ArgInfo& arg, int low, int high, int alignment) {
    RxBufferField field;
    field.key = arg.key;
    field.driverDefault = positiveArgument(arg.value);
    const auto& range = arg.range;
    int origin = 0, step = 1;
    if (range.maximum() > 0) {
        const auto whole = [](double n) { return n >= 0 && n <= 2147483647 && n == std::floor(n); };
        if (!whole(range.minimum()) || !whole(range.maximum()) || !whole(range.step()) || range.step() > high)
            return {};
        origin = int(range.minimum());
        step = std::max(1, int(range.step()));
        low = std::max(low, origin);
        high = std::min(high, int(range.maximum()));
    }
    // Intersect the device's stepped range with the transport's alignment.
    if (low > high) return {};
    low = (low + alignment - 1) / alignment * alignment;
    while (low <= high && (low - origin) % step) low += alignment;
    if (low > high) return {};
    field.minimum = low;
    field.step = std::lcm(step, alignment);
    field.maximum = low + (high - low) / field.step * field.step;
    std::vector<int> choices;
    for (const auto& option : arg.options) {
        const int n = positiveArgument(option);
        if (n && field.accepts(n)) choices.push_back(n);
    }
    if (!arg.options.empty() && choices.empty()) return {};
    field.choices = std::move(choices);
    return field;
}

RxBuffers readBuffers(SoapySDR::Device* device, unsigned rx, const std::string& driverKey) {
    RxBuffers result;
    const auto driver = lowerKey(driverKey);
    if (driver == "remote") return {};
    const bool blade = driver == "bladerf", pluto = driver == "plutosdr";
    result.rtl = driver == "rtlsdr";
    auto args = device->getStreamArgsInfo(SOAPY_SDR_RX, rx);
    // SoapyPlutoSDR accepts bufflen in IIO samples but advertises an empty list.
    if (pluto && args.empty()) {
        auto& arg = args.emplace_back();
        arg.key = "bufflen"; arg.units = "samples"; arg.type = SoapySDR::ArgInfo::INT;
    }
    for (const auto& arg : args) {
        const auto key = lowerKey(arg.key), unit = lowerKey(arg.units);
        if (arg.type != SoapySDR::ArgInfo::INT) continue;
        if (key == "buffers" || key == "numbuffers" || key == "buffer_count" || key == "buffercount") {
            result.count = bufferField(arg, 2, 64, 1);
            continue;
        }
        if (key != "bufflen" && key != "buflen" && key != "bufferlength" && key != "buffersize" &&
            key != "buffer_size" && key != "buffer_length") continue;
        // SoapyBladeRF's buflen feeds bladerf_sync_config in samples despite
        // the older module spelling its unit as bytes. RTL uses unsigned I/Q.
        const bool bytes = !blade && !pluto && (result.rtl || unit == "bytes" || unit == "byte" || unit == "b");
        if (!bytes && !blade && !pluto && unit != "samples" && unit != "sample") continue;
        const int alignment = result.rtl ? 512 : blade ? 1024 : pluto ? 256 : 1;
        result.length = bufferField(arg, result.rtl ? 4096 : 1024, 1048576, alignment);
        result.bytes = bytes;
        result.unitsPerSample = result.rtl ? 2 : bytes ? 0 : 1;
    }
    return result;
}

bool inRanges(double value, const SoapySDR::RangeList& ranges) {
    // Some drivers expose no range metadata. In that case the setter is the
    // authority; its exception is surfaced to the caller.
    if (ranges.empty()) return true;
    return std::any_of(ranges.begin(), ranges.end(), [value](const SoapySDR::Range& range) {
        return value >= range.minimum() && value <= range.maximum();
    });
}

struct DeviceOption {
    SoapySDR::ArgInfo info;
    bool channel = false;
};

DeviceOption findOption(SoapySDR::Device* device, unsigned rx, const std::string& canonical) {
    const auto matches = [&](const std::string& key) {
        return key == canonical || (canonical == "tracking_filter" && (key=="trackingFilter" || key=="r820t_tracking_filter"))
            || (canonical=="hdr" && key=="hdr_mode") || (canonical == "rtl_agc" && key == "digital_agc")
            || (canonical == "biastee" && (key == "bias_tee"
                || (key == "bias_tx" && device->getDriverKey() == "HackRF")));
    };
    // Drivers may put receiver controls on the device or on RX channel zero.
    for (bool channel : {false, true}) {
        SoapySDR::ArgInfoList options;
        try { options = channel ? device->getSettingInfo(SOAPY_SDR_RX, rx) : device->getSettingInfo(); }
        catch (...) { continue; }
        for (const auto& option : options) if (matches(option.key)) return {option, channel};
    }
    return {};
}

bool optionBoolean(const std::string& value) {
    if (value == "true" || value == "1") return true;
    if (value == "false" || value == "0") return false;
    throw std::runtime_error("设备返回无效的开关状态");
}

void applyOption(SoapySDR::Device* device, SoapySourceSettings& settings,
                 const std::string& key, const std::string& value, bool allowUnsupportedDefault = false) {
    if (key != "direct_samp" && key != "rtl_agc" && key != "offset_tune" && key != "biastee" && key != "bitpack" && key != "tracking_filter" && key != "hdr")
        throw std::runtime_error("未知设备设置: " + key);
    if (key == "direct_samp") {
        if (value != "0" && value != "1" && value != "2") throw std::runtime_error("直接采样模式须为 0、1 或 2");
    } else (void)optionBoolean(value);
    const std::string normalized = key == "direct_samp" ? value : (optionBoolean(value) ? "true" : "false");
    const auto option = findOption(device, settings.frontend.channel, key);
    if (option.info.key.empty()) {
        if (allowUnsupportedDefault && (value == "false" || value == "0")) return;
        throw std::runtime_error("所选设备未声明支持设置: " + key);
    }
    if (!option.info.options.empty()
        && std::find(option.info.options.begin(), option.info.options.end(), normalized) == option.info.options.end())
        throw std::runtime_error("所选设备不支持该选项值: " + key);
    const auto write = [&](const std::string& next) {
        if (option.channel) device->writeSetting(SOAPY_SDR_RX, settings.frontend.channel, option.info.key, next);
        else device->writeSetting(option.info.key, next);
    };
    const auto read = [&] {
        return option.channel ? device->readSetting(SOAPY_SDR_RX, settings.frontend.channel, option.info.key) : device->readSetting(option.info.key);
    };
    const auto before = read();
    try {
        write(normalized);
        const auto actual = read();
        if (key == "direct_samp") {
            if (actual != "0" && actual != "1" && actual != "2") throw std::runtime_error("设备返回无效的直接采样模式");
            settings.directSampling = actual[0] - '0';
        } else {
            const bool enabled = optionBoolean(actual);
            if (key == "rtl_agc") settings.rtlAgc = enabled;
            else if (key == "offset_tune") settings.offsetTuning = enabled;
            else if (key == "bitpack") settings.bitpack = enabled;
            else if (key == "tracking_filter") settings.frontend.trackingFilter = enabled;
            else if (key == "hdr") settings.frontend.hdr = enabled;
            else settings.biasTee = enabled;
        }
    } catch (...) {
        // A rejected value must not leave a changed hardware state hidden from UI.
        if (!before.empty()) { try { write(before); } catch (...) {} }
        throw;
    }
}

SoapyValueRange valueRange(const SoapySDR::Range& range) {
    return {range.minimum(), range.maximum(), std::isfinite(range.step()) && range.step() > 0.0 ? range.step() : 0.0};
}

bool validRange(const SoapySDR::Range& range) {
    return std::isfinite(range.minimum()) && std::isfinite(range.maximum()) && range.maximum() >= range.minimum();
}

std::vector<SoapyValueRange> readFrequencyRanges(SoapySDR::Device* device, unsigned rx) {
    std::vector<SoapyValueRange> ranges;
    for (const auto& range : device->getFrequencyRange(SOAPY_SDR_RX, rx)) {
        if (validRange(range) && range.minimum() >= 0.0 && range.maximum() > 0.0)
            ranges.push_back({range.minimum(), range.maximum(), 0.0});
    }
    return ranges;
}

SoapyCapabilities readCapabilities(SoapySDR::Device* device, unsigned rx) {
    const auto count = device->getNumChannels(SOAPY_SDR_RX);
    if (rx >= count)
        throw std::runtime_error("所选设备不提供接收通道");
    SoapyCapabilities result;
    result.channelCount = count; result.channel = rx;
    try { result.fullDuplexTx = device->getNumChannels(SOAPY_SDR_TX) > 0 && device->getFullDuplex(SOAPY_SDR_RX,rx)
                              && device->getFullDuplex(SOAPY_SDR_TX,0); } catch (...) {}
    try { result.clockSources=device->listClockSources(); result.currentClock=device->getClockSource(); } catch (...) {}
    try { result.ppsEpoch=device->hasHardwareTime("PPS"); } catch (...) {}
    try { result.timeSources=device->listTimeSources(); result.currentTime=device->getTimeSource(); } catch (...) {}
    result.driverKey = device->getDriverKey();
    result.hardwareKey = device->getHardwareKey();
    try { result.buffers = readBuffers(device, rx, result.driverKey); } catch (...) {}
    // Optional APIs vary across drivers, including older SoapyRemote servers.
    // A failing optional query should not hide the receiver's other controls.
    try { result.initialSampleRate = device->getSampleRate(SOAPY_SDR_RX, rx); } catch (...) {}
    try { result.initialFrequency = device->getFrequency(SOAPY_SDR_RX, rx); } catch (...) {}
    try {
        for (const auto& name : device->listAntennas(SOAPY_SDR_RX, rx)) {
            if (!name.empty() && std::find(result.antennas.begin(), result.antennas.end(), name) == result.antennas.end())
                result.antennas.push_back(name);
        }
    } catch (...) {}
    try {
        for (const auto& range : device->getBandwidthRange(SOAPY_SDR_RX, rx)) {
            if (validRange(range) && range.minimum() >= 0.0 && range.maximum() > 0.0)
                result.bandwidthRanges.push_back(valueRange(range));
        }
    } catch (...) {}
    try { result.bandwidths = device->listBandwidths(SOAPY_SDR_RX, rx); } catch (...) {}
    for (const auto& range : result.bandwidthRanges) {
        result.bandwidths.push_back(range.minimum);
        result.bandwidths.push_back(range.maximum);
    }
    std::erase_if(result.bandwidths, [&result](double hz) {
        return !std::isfinite(hz) || hz < 0.0 || hz > 100.0e6
            || (!result.bandwidthRanges.empty() && !result.supportsBandwidth(hz));
    });
    std::sort(result.bandwidths.begin(), result.bandwidths.end());
    result.bandwidths.erase(std::unique(result.bandwidths.begin(), result.bandwidths.end(), approximatelyEqual), result.bandwidths.end());
    try { result.frequencyRanges = readFrequencyRanges(device, rx); } catch (...) {}
    try {
        for (const auto& name : device->listGains(SOAPY_SDR_RX, rx)) {
            try {
                const auto range = device->getGainRange(SOAPY_SDR_RX, rx, name);
                if (!name.empty() && validRange(range) && range.maximum() > range.minimum()) {
                    result.gainStages.push_back({name, valueRange(range), {}});
                    // The aggregate gain is relative to the sum of the stage
                    // minima. This list is in the named tuner's own dB scale.
                    if (name == "TUNER") {
                        const auto info = device->getHardwareInfo();
                        result.gainStages.back().readTenths(valueOr(info, "tuner_gains_tenth_db"));
                    }
                }
            } catch (...) {}
        }
    } catch (...) {}
    try {
        for (const auto& range : device->getSampleRateRange(SOAPY_SDR_RX, rx)) {
            if (validRange(range) && range.minimum() > 0.0) result.sampleRateRanges.push_back(valueRange(range));
        }
    } catch (...) {}
    // Older drivers expose a discrete list, while newer drivers may provide
    // only ranges. Retain both so continuous ranges do not become a preset list.
    try { result.sampleRates = device->listSampleRates(SOAPY_SDR_RX, rx); } catch (...) {}
    for (const auto& range : result.sampleRateRanges) {
        result.sampleRates.push_back(range.minimum);
        result.sampleRates.push_back(range.maximum);
        if (range.step > 0.0 && (range.maximum - range.minimum) / range.step <= 128.0) {
            const auto count = static_cast<std::size_t>(std::floor((range.maximum - range.minimum) / range.step));
            for (std::size_t i = 1; i < count; ++i)
                result.sampleRates.push_back(range.minimum + static_cast<double>(i) * range.step);
        }
    }
    std::erase_if(result.sampleRates, [&result](double rate) {
        return !std::isfinite(rate) || rate < 1000.0 || rate > 100.0e6
            || (!result.sampleRateRanges.empty() && !result.supportsSampleRate(rate));
    });
    std::sort(result.sampleRates.begin(), result.sampleRates.end());
    result.sampleRates.erase(std::unique(result.sampleRates.begin(), result.sampleRates.end(), approximatelyEqual),
                            result.sampleRates.end());
    try {
        const auto gain = device->getGainRange(SOAPY_SDR_RX, rx);
        if (validRange(gain) && gain.maximum() > gain.minimum()) {
            const auto range = valueRange(gain);
            result.gainMinimum = range.minimum;
            result.gainMaximum = range.maximum;
            result.gainStep = range.step;
            result.gainSupported = true;
        }
    } catch (...) {}
    try { result.agcSupported = device->hasGainMode(SOAPY_SDR_RX, rx); } catch (...) {}
    // SoapySDR defines availability, but no portable PPM range/step API.
    try { result.ppmSupported = device->hasFrequencyCorrection(SOAPY_SDR_RX, rx); } catch (...) {}
    const auto directSampling = findOption(device, rx, "direct_samp").info;
    if (!directSampling.key.empty()) {
        for (int mode : {0, 1, 2}) {
            if (directSampling.options.empty() || std::find(directSampling.options.begin(), directSampling.options.end(),
                    std::to_string(mode)) != directSampling.options.end()) result.directSamplingModes.push_back(mode);
        }
    }
    result.directSamplingSupported = !result.directSamplingModes.empty();
    result.rtlAgcSupported = !findOption(device, rx, "rtl_agc").info.key.empty();
    // librtlsdr rejects offset tuning on R82xx. The SoapyRTLSDR wrapper
    // advertises it anyway and can cache a value even when librtlsdr rejects it.
    const bool lowIfRtl = rtlDriver(result.driverKey)
        && (result.hardwareKey == "R820T" || result.hardwareKey == "R828D");
    result.offsetTuningSupported = !lowIfRtl && !findOption(device, rx, "offset_tune").info.key.empty();
    result.biasTeeSupported = !findOption(device, rx, "biastee").info.key.empty();
    const auto booleanOption = [&](const char* key) {
        const auto info=findOption(device,rx,key).info;
        return !info.key.empty() && info.type==SoapySDR::ArgInfo::BOOL;
    };
    result.trackingSupported=booleanOption("tracking_filter"); result.hdrSupported=booleanOption("hdr");
    result.bitpackSupported = !findOption(device, rx, "bitpack").info.key.empty();
    if (result.driverKey == "Airspy" || result.driverKey == "airspy") {
        const auto supportsStage = [&](std::string_view name, int low, int high) {
            return std::any_of(result.gainStages.begin(), result.gainStages.end(), [&](const auto& stage) {
                if (stage.name != name) return false;
                for (int step = low; step <= high; ++step)
                    if (!containsValue(stage.range, step)) return false;
                return true;
            });
        };
        result.airspyGainPresets = supportsStage("LNA", 0, 14) && supportsStage("MIX", 0, 12) && supportsStage("VGA", 4, 13);
    }
    result.known = true;
    return result;
}

std::map<std::string, double> readGainStages(SoapySDR::Device* device, const SoapyCapabilities& capabilities) {
    std::map<std::string, double> values;
    for (const auto& stage : capabilities.gainStages) {
        try {
            const double actual = device->getGain(SOAPY_SDR_RX, capabilities.channel, stage.name);
            if (std::isfinite(actual)) values.emplace(stage.name, actual);
        } catch (...) {}
    }
    return values;
}

const SoapyGainStage* findGainStage(const SoapyCapabilities& capabilities, const std::string& name) {
    const auto stage = std::find_if(capabilities.gainStages.begin(), capabilities.gainStages.end(),
        [&name](const auto& item) { return item.name == name; });
    return stage != capabilities.gainStages.end() ? &*stage : nullptr;
}

double readBandwidth(SoapySDR::Device* device,unsigned rx) {
    const double actual = device->getBandwidth(SOAPY_SDR_RX, rx);
    if (!std::isfinite(actual) || actual < 0.0) throw std::runtime_error("驱动返回无效的硬件带宽");
    return actual;
}

std::string deviceError(const std::string& args, const std::string& prefix, const std::string& detail) {
    const auto values = SoapySDR::KwargsFromString(args);
    if (valueOr(values, "driver") == "remote" || values.contains("remote"))
        return prefix + detail + "；远程接收需安装 SoapyRemote 模块，并在目标主机运行 SoapySDRServer。";
    return prefix + detail;
}
#endif
} // namespace

void SoapyGainStage::readTenths(std::string_view table) {
    steps.clear();
    if (table.empty() || table.size() > 4096) return;
    std::vector<double> parsed;
    for (;;) {
        const auto token = table.substr(0, table.find(','));
        int tenth = 0;
        if (token.empty() || parsed.size() >= 256) return;
        const auto end = token.data() + token.size();
        const auto [ptr, ec] = std::from_chars(token.data(), end, tenth);
        const double db = tenth / 10.0;
        if (ptr != end || ec != std::errc{} || !containsValue(range, db) ||
            (!parsed.empty() && parsed.back() >= db)) return;
        parsed.push_back(db);
        if (token.size() == table.size()) break;
        table.remove_prefix(token.size() + 1);
    }
    if (parsed.size() > 1 && approximatelyEqual(parsed.front(), range.minimum)
        && approximatelyEqual(parsed.back(), range.maximum))
        steps = std::move(parsed);
}

bool SoapyCapabilities::supportsSampleRate(double rate) const {
    if (!std::isfinite(rate) || rate < 1000.0 || rate > 100.0e6) return false;
    return (sampleRates.empty() && sampleRateRanges.empty()) || supportsValue(rate, sampleRates, sampleRateRanges);
}

bool SoapyCapabilities::supportsBandwidth(double hz) const {
    return std::isfinite(hz) && hz >= 0.0 && hz <= 100.0e6 && supportsValue(hz, bandwidths, bandwidthRanges);
}

bool SoapyCapabilities::supportsFrequency(double hz) const {
    return validFrequency(hz) && (frequencyRanges.empty() || supportsValue(hz, {}, frequencyRanges));
}

struct SoapySource::Impl {
    SourceInfo info;
    SoapySourceSettings settings;
    SoapyCapabilities capabilities;
    mutable std::mutex mutex;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> active{false};
    bool open = false;
    double requestedBandwidth = -1.0;
    std::string error;
    std::atomic<std::uint64_t> overflows{0};
    std::uint64_t failedChanges=0;
    std::vector<ComplexDecimator> decimators;
    std::vector<cf32> stageA, stageB;
    std::vector<cf32> reference; ReferenceCanceller canceller;
    std::atomic<std::shared_ptr<CoherentCapture>> dualCapture;

    static constexpr unsigned decimatorTaps = 63;
    unsigned inputPhase = 0;
    std::optional<std::int64_t> previousAdcTime;
    unsigned previousAdcCount=0;
    void resetDecimation() {
        if (auto capture=dualCapture.load()) capture->gap();
        previousAdcTime.reset();
        inputPhase = 0;
        canceller.reset();
        for (auto& decimator : decimators) decimator.reset();
    }
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    SoapySDR::Device* device = nullptr;
    SoapySDR::Stream* stream = nullptr;

    void readGain(SoapySourceSettings& next) {
        const auto ch=next.frontend.channel;
        if (capabilities.gainSupported) {
            const auto gain=device->getGain(SOAPY_SDR_RX,ch);
            const auto range=device->getGainRange(SOAPY_SDR_RX,ch);
            if (!std::isfinite(gain) || !(gain>=range.minimum() && gain<=range.maximum()))
                throw std::runtime_error("驱动返回的总增益无效或超出范围");
            next.gain=gain;
        }
        auto stages=readGainStages(device,capabilities);
        for (const auto& [name,previous]:settings.frontend.gainStages) {
            if (!stages.contains(name)) throw std::runtime_error("驱动未返回增益级状态: "+name);
        }
        for (const auto& stage:capabilities.gainStages) {
            auto it=stages.find(stage.name);
            if (it!=stages.end() && !(it->second>=stage.range.minimum && it->second<=stage.range.maximum))
                throw std::runtime_error("驱动返回的增益级超出范围: "+stage.name);
        }
        next.frontend.gainStages=std::move(stages);
    }
    bool restoreGain() {
        const auto ch=settings.frontend.channel;
        if (capabilities.gainSupported) device->setGain(SOAPY_SDR_RX,ch,settings.gain);
        for (const auto& [name,value]:settings.frontend.gainStages)
            if (device->getGain(SOAPY_SDR_RX,ch,name)!=value)
                device->setGain(SOAPY_SDR_RX,ch,name,value);
        auto check=settings;
        readGain(check);
        return std::abs(check.gain-settings.gain)<1e-5 && check.frontend.gainStages==settings.frontend.gainStages;
    }
    template<class Change,class Undo>
    bool transaction(const char* context,Change change,Undo undo) {
        // Publish a complete validated readback or verify the last good state.
        // A setter can modify hardware before it throws.
        auto next=settings;
        try {
            change(next);
            settings=std::move(next);
            info.centerFrequency=settings.centerFrequency;
            resetDecimation();
            error.clear();
            return true;
        } catch (const std::exception& e) { error=std::string(context)+e.what(); }
        catch (...) { error=std::string(context)+"驱动抛出未知异常"; }
        resetDecimation();
        ++failedChanges;
        try { if (undo()) {error+="，已恢复原设置"; return false;} } catch (...) {}
        error+="，回滚失败，实际硬件状态未知，已停止接收并关闭设备";
        release();
        return false;
    }
    void release() noexcept {
        if (device == nullptr) return;
        if (stream != nullptr) {
            if (active.exchange(false, std::memory_order_acq_rel)) {
                try { device->deactivateStream(stream); } catch (...) {}
            }
            try { device->closeStream(stream); } catch (...) {}
            stream = nullptr;
        }
        try { SoapySDR::Device::unmake(device); } catch (...) {}
        device = nullptr;
        open = false;
    }
#endif
};

bool SoapySource::available() {
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    return true;
#else
    return false;
#endif
}

std::vector<SoapyDeviceInfo> SoapySource::enumerate(std::string* error, const std::string& filterArgs) {
    if (error != nullptr) error->clear();
    std::vector<SoapyDeviceInfo> result;
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        const auto devices = SoapySDR::Device::enumerate(SoapySDR::KwargsFromString(filterArgs));
        result.reserve(devices.size());
        for (std::size_t i = 0; i < devices.size(); ++i) {
            const auto& args = devices[i];
            SoapyDeviceInfo found;
            found.args = SoapySDR::KwargsToString(args);
            found.driver = valueOr(args, "driver", "SoapySDR");
            found.id = found.args;
            found.label = valueOr(args, "label", found.driver + " #" + std::to_string(i));
            result.push_back(std::move(found));
        }
        if (result.empty() && error != nullptr)
            *error = deviceError(filterArgs, "未发现 SDR 设备。", "请检查设备连接、筛选参数及对应驱动。");
    } catch (const std::exception& exception) {
        if (error != nullptr) *error = deviceError(filterArgs, "SoapySDR 设备枚举失败: ", exception.what());
    } catch (...) {
        if (error != nullptr) *error = "SoapySDR 设备枚举失败：驱动抛出未知异常";
    }
#else
    (void)filterArgs;
    if (error != nullptr) *error = kUnavailable;
#endif
    return result;
}

SoapyCapabilities SoapySource::queryCapabilities(const std::string& deviceArgs, std::string* error,unsigned rx) {
    if (error != nullptr) error->clear();
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    SoapySDR::Device* device = nullptr;
    try {
        auto args = SoapySDR::KwargsFromString(deviceArgs);
        if (args.empty()) {
            const auto devices = SoapySDR::Device::enumerate();
            if (devices.empty()) throw std::runtime_error("未发现 SDR 设备");
            args = devices.front();
        }
        device = SoapySDR::Device::make(args);
        if (device == nullptr) throw std::runtime_error("驱动未能打开所选接收机");
        auto result = readCapabilities(device,rx);
        if (args.contains("remote") || valueOr(args,"driver") == "remote") result.buffers = {};
        auto* releasing = std::exchange(device, nullptr);
        SoapySDR::Device::unmake(releasing);
        return result;
    } catch (const std::exception& exception) {
        if (error != nullptr) *error = deviceError(deviceArgs, "读取设备能力失败: ", exception.what());
    } catch (...) {
        if (error != nullptr) *error = "读取设备能力失败：驱动抛出未知异常";
    }
    if (device != nullptr) {
        try { SoapySDR::Device::unmake(device); } catch (...) {}
    }
#else
    (void)deviceArgs;
    if (error != nullptr) *error = kUnavailable;
#endif
    return {};
}

SoapySource::SoapySource(SoapySourceSettings settings, const RxBufferProfiles* profiles) : impl_(std::make_unique<Impl>()) {
    impl_->settings = std::move(settings);
    impl_->info.type = "soapy";
    impl_->info.name = "SoapySDR 硬件接收机";
    impl_->info.sampleRate = impl_->settings.sampleRate;
    impl_->info.centerFrequency = impl_->settings.centerFrequency;
    if (impl_->settings.airspy.spyVerter) impl_->settings.frequencyShift = impl_->settings.airspy.displayShift();
    // Both RX channels need the same request, not the first channel's quantized readback.
    const auto requested = impl_->settings;
    const bool airspyPreset = requested.airspy.gainMode == AirspyGainMode::Linearity
        || requested.airspy.gainMode == AirspyGainMode::Sensitivity;
    if ((!airspyPreset && requested.airspy.gainMode != AirspyGainMode::Manual) || !requested.airspy.supportsRf(requested.centerFrequency) || !std::isfinite(requested.airspy.spyVerterPpm)
        || std::abs(requested.airspy.spyVerterPpm) > kSpyVerterMaxPpm
        || (airspyPreset && (requested.airspy.gainIndex < 0 || requested.airspy.gainIndex > kAirspyMaxGainIndex))) {
        impl_->error = "Airspy 增益档位或 SpyVerter 频率参数无效";
        return;
    }
    if (!std::isfinite(requested.sampleRate) || requested.sampleRate < 1000.0 || requested.sampleRate > 100.0e6
        || !validFrequency(requested.centerFrequency) || !std::isfinite(requested.gain)
        || !std::isfinite(requested.frequencyShift) || std::abs(requested.frequencyShift) > 9999999999.0
        || !validFrequency(requested.centerFrequency - requested.frequencyShift)
        || requested.directSampling < 0 || requested.directSampling > 2
        || !std::isfinite(requested.frequencyCorrection) || std::abs(requested.frequencyCorrection) > 1000.0) {
        impl_->error = "SDR 设备参数无效：请检查采样率、中心频率、增益与 PPM";
        return;
    }
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        // With no explicit selector, obtain a concrete enumerated device first.
        // This makes an absent device a clear failure instead of a demo fallback.
        auto args = SoapySDR::KwargsFromString(requested.deviceArgs);
        if (args.empty()) {
            const auto devices = SoapySDR::Device::enumerate();
            if (devices.empty()) {
                impl_->error = "没有可打开的 SDR 设备。请连接接收机并安装对应 SoapySDR 模块。";
                return;
            }
            args = devices.front();
        }
        // Resolve an unqualified RTL selector while the dongle is still free.
        // Some SoapyRTLSDR versions expose the USB serial only at enumeration.
        if (valueOr(args,"driver") == "rtlsdr" && valueOr(args,"serial").empty()) {
            const auto matches=SoapySDR::Device::enumerate(args);
            if (!matches.empty()) args.insert(matches.front().begin(),matches.front().end());
        }
        impl_->device = SoapySDR::Device::make(args);
        if (impl_->device == nullptr) {
            impl_->error = "SoapySDR 未能打开所选接收机";
            return;
        }
        auto* device = impl_->device;
        impl_->capabilities = readCapabilities(device,requested.frontend.channel);
        auto selectReference=[&](const std::string& wanted, bool clock) {
            if (wanted.empty()) return;
            auto& caps=impl_->capabilities;
            const auto& choices=clock ? caps.clockSources : caps.timeSources;
            if (std::find(choices.begin(),choices.end(),wanted)==choices.end()) throw std::runtime_error("驱动未声明所选参考源: "+wanted);
            if (clock) { device->setClockSource(wanted); caps.currentClock=device->getClockSource(); }
            else { device->setTimeSource(wanted); caps.currentTime=device->getTimeSource(); }
            if ((clock ? caps.currentClock : caps.currentTime)!=wanted) throw std::runtime_error("参考源读回与请求不符");
        };
        selectReference(requested.frontend.clockSource,true);
        selectReference(requested.frontend.timeSource,false);
        auto& identity=impl_->capabilities.calibrationId;
        identity=valueOr(args,"serial");
        if (identity.empty()) {
            try {
                const auto info=device->getHardwareInfo();
                identity=valueOr(info,"serial",valueOr(info,"serialNumber"));
            } catch (...) {}
        }
        if (identity.empty()) identity=valueOr(args,"device_id",valueOr(args,"addr",valueOr(args,"path")));
        auto& buffers = impl_->capabilities.buffers;
        if (args.contains("remote") || valueOr(args,"driver") == "remote") buffers = {};
        if (buffers.available()) {
            auto& profile = impl_->capabilities.bufferProfile;
            profile = lowerKey(impl_->capabilities.driverKey) + "/" +
                (identity.empty() ? "args/" + requested.deviceArgs : "id/" + identity);
            if (profiles) {
                const auto saved = profiles->find(profile);
                if (saved != profiles->end()) {
                    if (buffers.accepts(saved->second)) buffers.request = saved->second;
                    else buffers.fallback = true;
                } else if (buffers.rtl && buffers.automatic() && impl_->capabilities.hardwareKey == "FC0013") {
                    buffers.request.mode = RxBufferMode::Automatic;
                }
            } else buffers.request = requested.buffers;
        } else if (!profiles && requested.buffers.mode != RxBufferMode::Driver) {
            throw std::runtime_error("此设备不支持接收缓冲设置");
        }
        if (!impl_->capabilities.supportsSampleRate(requested.sampleRate))
            throw std::runtime_error("所选设备不支持此采样率");
        if (impl_->capabilities.directSamplingSupported || requested.directSampling != 0) {
            applyOption(device, impl_->settings, "direct_samp", std::to_string(requested.directSampling));
            impl_->capabilities.frequencyRanges = readFrequencyRanges(device, impl_->settings.frontend.channel);
        }
        const double hardwareFrequency = requested.centerFrequency - requested.frequencyShift;
        if (!impl_->capabilities.supportsFrequency(hardwareFrequency))
            throw std::runtime_error("中心频率超出所选设备的调谐范围");
        device->setSampleRate(SOAPY_SDR_RX, requested.frontend.channel, requested.sampleRate);
        applyOption(device, impl_->settings, "rtl_agc", requested.rtlAgc ? "true" : "false", true);
        if (impl_->settings.directSampling == 0 && impl_->capabilities.offsetTuningSupported)
            applyOption(device, impl_->settings, "offset_tune", requested.offsetTuning ? "true" : "false");
        else impl_->settings.offsetTuning = false;
        auto& frontend = impl_->settings.frontend;
        const auto& capabilities = impl_->capabilities;
        if (!frontend.antenna.empty()) {
            if (std::find(capabilities.antennas.begin(), capabilities.antennas.end(), frontend.antenna) == capabilities.antennas.end())
                throw std::runtime_error("设备不支持所保存的天线接口");
            device->setAntenna(SOAPY_SDR_RX, requested.frontend.channel, frontend.antenna);
            frontend.antenna = device->getAntenna(SOAPY_SDR_RX, requested.frontend.channel);
        } else if (!capabilities.antennas.empty()) {
            try { frontend.antenna = device->getAntenna(SOAPY_SDR_RX, requested.frontend.channel); } catch (...) {}
        }
        impl_->requestedBandwidth = frontend.bandwidthHz;
        if (frontend.bandwidthHz >= 0.0) {
            if (!capabilities.supportsBandwidth(frontend.bandwidthHz)) throw std::runtime_error("设备不支持所保存的硬件带宽");
            device->setBandwidth(SOAPY_SDR_RX, requested.frontend.channel, frontend.bandwidthHz);
            frontend.bandwidthHz = readBandwidth(device, requested.frontend.channel);
        } else if (!capabilities.bandwidths.empty() || !capabilities.bandwidthRanges.empty()) {
            try { frontend.bandwidthHz = readBandwidth(device, requested.frontend.channel); } catch (...) {}
        }
        if (airspyPreset && !capabilities.airspyGainPresets)
            throw std::runtime_error("所选驱动未提供 Airspy 的 LNA / MIX / VGA 增益级");
        device->setFrequency(SOAPY_SDR_RX, requested.frontend.channel, hardwareFrequency);
        if (impl_->capabilities.agcSupported && impl_->settings.directSampling == 0) {
            device->setGainMode(SOAPY_SDR_RX, requested.frontend.channel, !airspyPreset && requested.automaticGain);
            impl_->settings.automaticGain = device->getGainMode(SOAPY_SDR_RX, requested.frontend.channel);
            if (airspyPreset && impl_->settings.automaticGain)
                throw std::runtime_error("Airspy 增益模式要求关闭硬件 AGC");
        } else if (requested.automaticGain && impl_->settings.directSampling == 0) {
            throw std::runtime_error("所选设备不支持硬件自动增益");
        }
        if (airspyPreset) {
            const auto stages = airspyGainStages(requested.airspy.gainMode, requested.airspy.gainIndex);
            device->setGain(SOAPY_SDR_RX, requested.frontend.channel, "VGA", stages.vga);
            device->setGain(SOAPY_SDR_RX, requested.frontend.channel, "MIX", stages.mix);
            device->setGain(SOAPY_SDR_RX, requested.frontend.channel, "LNA", stages.lna);
        } else if (!impl_->settings.automaticGain && impl_->settings.directSampling == 0) {
            const double gain = capabilities.gainSupported
                ? std::clamp(requested.gain, capabilities.gainMinimum, capabilities.gainMaximum) : requested.gain;
            if (frontend.gainStages.empty() && capabilities.gainSupported) device->setGain(SOAPY_SDR_RX, requested.frontend.channel, gain);
            for (const auto& [name, value] : frontend.gainStages) {
                const auto* stage = findGainStage(capabilities, name);
                if (!stage || !std::isfinite(value) || value < stage->range.minimum || value > stage->range.maximum)
                    throw std::runtime_error("设备不支持所保存的增益级设置: " + name);
                device->setGain(SOAPY_SDR_RX, requested.frontend.channel, name, value);
            }
        }
        if (!impl_->settings.automaticGain && !requested.directSampling) {
            // Validate the requested stages before replacing the saved values.
            impl_->readGain(impl_->settings);
        } else frontend.gainStages = readGainStages(device, capabilities);
        if (impl_->capabilities.ppmSupported) {
            device->setFrequencyCorrection(SOAPY_SDR_RX, requested.frontend.channel, requested.frequencyCorrection);
            impl_->settings.frequencyCorrection = device->getFrequencyCorrection(SOAPY_SDR_RX, requested.frontend.channel);
        } else if (std::abs(requested.frequencyCorrection) > 1.0e-9) {
            throw std::runtime_error("所选设备不支持 PPM 频率校正");
        }
        impl_->info.name = "SoapySDR · " + valueOr(args, "label", device->getDriverKey() + " / " + device->getHardwareKey());
        impl_->info.sampleRate = device->getSampleRate(SOAPY_SDR_RX, requested.frontend.channel);
        const auto lo=device->getFrequency(SOAPY_SDR_RX,requested.frontend.channel);
        impl_->info.centerFrequency=lo+requested.frequencyShift;
        if (!validFrequency(lo) || !inRanges(lo,device->getFrequencyRange(SOAPY_SDR_RX,requested.frontend.channel))
            || !validReceiveFrequency(impl_->info.centerFrequency) || !requested.airspy.supportsRf(impl_->info.centerFrequency)
            || !(std::abs(impl_->settings.frequencyCorrection)<=1000.0))
            throw std::runtime_error("设备返回无效的中心频率或 PPM");
        if (!std::isfinite(impl_->info.sampleRate) || impl_->info.sampleRate < 1000.0 || impl_->info.sampleRate > 100.0e6
            || !validFrequency(impl_->info.centerFrequency))
            throw std::runtime_error("设备返回无效的实际采样率或中心频率");
        impl_->settings.sampleRate = impl_->info.sampleRate;
        if (!std::has_single_bit(requested.decimation) || requested.decimation > 32
            || impl_->info.sampleRate / requested.decimation < 24000.0)
            throw std::runtime_error("软件抽取后采样率必须至少为 24 kSa/s");
        impl_->info.sampleRate /= requested.decimation;
        for (unsigned stage = requested.decimation; stage > 1; stage /= 2)
            impl_->decimators.emplace_back(designLowpass(Impl::decimatorTaps, 0.25, WindowType::BlackmanHarris), 2);
        applyOption(device, impl_->settings, "bitpack", requested.bitpack ? "true" : "false", true);
        if (impl_->capabilities.trackingSupported) applyOption(device,impl_->settings,"tracking_filter",requested.frontend.trackingFilter ? "true" : "false");
        if (impl_->capabilities.hdrSupported) applyOption(device,impl_->settings,"hdr",requested.frontend.hdr ? "true" : "false");
        impl_->settings.centerFrequency = impl_->info.centerFrequency;
        std::vector<size_t> inputs{requested.frontend.channel};
        if (const int ch=requested.frontend.referenceChannel;ch>=0) {
            if (size_t(ch)>=capabilities.channelCount || unsigned(ch)==requested.frontend.channel) throw std::runtime_error("需要两个不同的相干 RX 通道");
            device->setSampleRate(SOAPY_SDR_RX,ch,requested.sampleRate); device->setFrequency(SOAPY_SDR_RX,ch,hardwareFrequency);
            if (std::abs(device->getSampleRate(SOAPY_SDR_RX,ch)-impl_->settings.sampleRate)>.01 ||
                std::abs(device->getFrequency(SOAPY_SDR_RX,ch)+requested.frequencyShift-impl_->info.centerFrequency)>.5)
                throw std::runtime_error("双通道采样率或实际 LO 不一致");
            inputs.push_back(ch);
        }
        // settings.sampleRate is the hardware readback before software decimation.
        const auto streamArgs = buffers.arguments(impl_->settings.sampleRate);
        impl_->stream = device->setupStream(SOAPY_SDR_RX, SOAPY_SDR_CF32, inputs, streamArgs);
        if (impl_->stream == nullptr) throw std::runtime_error("设备未能建立 CF32 接收流");
        impl_->settings.buffers = buffers.request;
        if (buffers.available()) {
            try {
                const auto mtu = device->getStreamMTU(impl_->stream);
                if (mtu > 0 && mtu <= 100000000) buffers.mtu = int(mtu);
            } catch (...) {}
            // Only the bundled RTL module defines its MTU as a whole USB block.
            if (buffers.rtl && buffers.mtu > 0)
                buffers.intervalMs = 1000. * buffers.mtu / impl_->settings.sampleRate;
            spdlog::info("RX buffer: mode={}, size={} {}, count={}, MTU={} Sa, estimated interval={:.3f} ms",
                int(buffers.request.mode), buffers.size, buffers.bytes ? "bytes" : "samples",
                buffers.depth, buffers.mtu, buffers.intervalMs);
        }
        applyOption(device, impl_->settings, "biastee", requested.biasTee ? "true" : "false", true);
        impl_->open = true;
        spdlog::info("Opened {}: rate={} Sa/s, center={} Hz", impl_->info.name,
                     impl_->info.sampleRate, impl_->info.centerFrequency);
    } catch (const std::exception& exception) {
        impl_->error = deviceError(requested.deviceArgs, "SDR 设备打开失败: ", exception.what());
        impl_->release();
    } catch (...) {
        impl_->error = "SDR 设备打开失败：驱动抛出未知异常";
        impl_->release();
    }
#else
    (void)profiles;
    impl_->error = kUnavailable;
#endif
}

SoapySource::~SoapySource() {
    requestStop();
    std::lock_guard lock(impl_->mutex);
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    impl_->release();
#endif
}

const SourceInfo& SoapySource::info() const { return impl_->info; }
std::uint64_t SoapySource::overflowEvents() const { return impl_->overflows.load(std::memory_order_relaxed); }
std::uint64_t SoapySource::failedChanges() const { return impl_->failedChanges; }
bool SoapySource::isOpen() const { return impl_->open; }
const std::string& SoapySource::error() const { return impl_->error; }
const SoapyCapabilities& SoapySource::capabilities() const { return impl_->capabilities; }
const SoapySourceSettings& SoapySource::settings() const { return impl_->settings; }
std::string SoapySource::lastError() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->error;
}

bool SoapySource::start(std::string* error) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) {
        if (error != nullptr) *error = impl_->error;
        return false;
    }
    if (impl_->active.load(std::memory_order_acquire)) return true;
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        impl_->resetDecimation();
        const int result = impl_->device->activateStream(impl_->stream);
        if (result != 0) throw std::runtime_error(SoapySDR::errToStr(result));
        impl_->overflows.store(0, std::memory_order_relaxed);
        impl_->cancelled.store(false, std::memory_order_release);
        impl_->active.store(true, std::memory_order_release);
        impl_->error.clear();
        return true;
    } catch (const std::exception& exception) {
        impl_->error = std::string("SDR 接收流启动失败: ") + exception.what();
    } catch (...) {
        impl_->error = "SDR 接收流启动失败：驱动抛出未知异常";
    }
#endif
    if (error != nullptr) *error = impl_->error;
    return false;
}

void SoapySource::requestStop() {
    // Do not call deactivateStream concurrently with readStream: Soapy stream
    // handles need not have internal locking. readStream times out within 20 ms.
    impl_->cancelled.store(true, std::memory_order_release);
}

void SoapySource::stop() {
    requestStop();
    std::lock_guard lock(impl_->mutex);
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    if (!impl_->active.exchange(false, std::memory_order_acq_rel)) return;
    try {
        const int result = impl_->device->deactivateStream(impl_->stream);
        if (result != 0) impl_->error = std::string("SDR 接收流停止失败: ") + SoapySDR::errToStr(result);
    } catch (const std::exception& exception) {
        impl_->error = std::string("SDR 接收流停止失败: ") + exception.what();
    } catch (...) {
        impl_->error = "SDR 接收流停止失败：驱动抛出未知异常";
    }
#endif
}

void SoapySource::setDualCapture(std::shared_ptr<CoherentCapture> capture) {
    impl_->dualCapture.store(std::move(capture));
}
std::ptrdiff_t SoapySource::read(cf32* dst, std::size_t maxSamples) {
    (void)dst;
    if (impl_->cancelled.load(std::memory_order_acquire) || maxSamples == 0) return 0;
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open || !impl_->active.load(std::memory_order_acquire)) {
        if (impl_->error.empty()) impl_->error = "SDR 接收流尚未启动";
        return -1;
    }
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        blockTimeNs_.reset(); blockGap_={};
        const bool decimating = !impl_->decimators.empty();
        const auto requested = decimating ? std::min<std::size_t>(32768, maxSamples * impl_->settings.decimation) : maxSamples;
        if (decimating) impl_->stageA.resize(requested);
        const bool dual=impl_->settings.frontend.referenceChannel>=0;
        if (dual) impl_->reference.resize(requested);
        auto* primary=decimating ? impl_->stageA.data() : dst;
        void* buffers[] = {primary,impl_->reference.data()};
        int flags = 0;
        long long timeNs = 0;
        const int count = impl_->device->readStream(impl_->stream, buffers, requested, flags, timeNs, 20000);
        if (impl_->cancelled.load(std::memory_order_acquire)) return 0;
        if (count == SOAPY_SDR_TIMEOUT) return 0;
        if (count == SOAPY_SDR_OVERFLOW) {
            impl_->resetDecimation();
            const auto events = impl_->overflows.fetch_add(1, std::memory_order_relaxed) + 1;
            if (events == 1 || events % 100 == 0)
                spdlog::warn("SDR receive overflow: {} event(s), samples were lost", events);
            return 0;
        }
        if (count < 0) {
            impl_->error = std::string("SDR 读取失败: ") + SoapySDR::errToStr(count);
            return -1;
        }
        if (static_cast<std::size_t>(count) > requested) {
            impl_->error = "SDR 驱动返回了超出请求长度的样本计数";
            return -1;
        }
        const auto factor = impl_->settings.decimation;
        if (count>0 && (decimating || dual)) {
            // A hardware timestamp jump can be the only indication of a gap.
            // Detect it before stateful work, even when decimation would hide
            // a sub-sample jump from the receiver's output clock.
            if (flags & SOAPY_SDR_HAS_TIME) {
                if (impl_->previousAdcTime) {
                    const auto prev=*impl_->previousAdcTime;
                    const auto delta=timeNs>=prev ? double(std::uint64_t(timeNs)-std::uint64_t(prev))
                                                 : -double(std::uint64_t(prev)-std::uint64_t(timeNs));
                    const double rate=impl_->info.sampleRate*factor;
                    const double missing=delta*rate/1.e9-impl_->previousAdcCount;
                    if (std::abs(missing)>std::max(.6,rate*2.e-9)) {
                        const auto phase=(factor-impl_->inputPhase)%factor;
                        const auto outputGap=(missing-phase)/factor;
                        if (outputGap>=.5 && outputGap<impl_->info.sampleRate*86400 &&
                            std::abs(outputGap-std::round(outputGap))<=std::max(.1,impl_->info.sampleRate*2.e-9))
                            blockGap_.add(Gap::Clock,std::uint64_t(std::llround(outputGap)));
                        else blockGap_.add(Gap::Clock);
                        impl_->resetDecimation();
                    }
                }
                impl_->previousAdcTime=timeNs;
                impl_->previousAdcCount=unsigned(count);
            } else impl_->previousAdcTime.reset();
        }
        if (dual && count>0) {
            if (auto capture=impl_->dualCapture.load())
                capture->feed({primary,size_t(count)},{impl_->reference.data(),size_t(count)},
                    impl_->info.sampleRate*factor,impl_->info.centerFrequency,
                    flags & SOAPY_SDR_HAS_TIME ? std::optional<std::int64_t>(timeNs):std::nullopt);
            impl_->canceller.process(primary,impl_->reference.data(),size_t(count));
        }
        if (count > 0 && (flags & SOAPY_SDR_HAS_TIME)) {
            // The first output is triggered at the next decimation phase zero.
            // Each 2:1 FIR contributes its group delay at its own input rate.
            const auto first = int((factor - impl_->inputPhase) % factor);
            const int delay = int((Impl::decimatorTaps - 1) / 2 * (factor - 1));
            const auto offset = std::llround((first - delay) * 1.e9 / (impl_->info.sampleRate * factor));
            if ((offset >= 0 && timeNs <= std::numeric_limits<long long>::max() - offset) ||
                (offset < 0 && timeNs >= std::numeric_limits<long long>::min() - offset))
                blockTimeNs_ = timeNs + offset;
        }
        impl_->inputPhase = (impl_->inputPhase + unsigned(count)) % factor;
        if (!decimating || count == 0) return count;
        impl_->stageA.resize(static_cast<std::size_t>(count));
        for (auto& stage : impl_->decimators) {
            stage.process(impl_->stageA.data(), impl_->stageA.size(), impl_->stageB);
            impl_->stageA.swap(impl_->stageB);
        }
        std::copy(impl_->stageA.begin(), impl_->stageA.end(), dst);
        return static_cast<std::ptrdiff_t>(impl_->stageA.size());
    } catch (const std::exception& exception) {
        impl_->error = std::string("SDR 读取失败: ") + exception.what();
    } catch (...) {
        impl_->error = "SDR 读取失败：驱动抛出未知异常";
    }
#endif
    return -1;
}

bool SoapySource::setCenterFrequency(double hz) { return retune(hz,{}); }
bool SoapySource::retune(double hz,const SoapyRetune& request) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
    if (!validReceiveFrequency(hz)) { impl_->error = "中心频率无效"; return false; }
    if (!impl_->settings.airspy.supportsRf(hz)) { impl_->error = "SpyVerter 中心频率须在 1 kHz 至 60 MHz 内"; return false; }
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        const auto& previous=impl_->settings;
        const auto ch=previous.frontend.channel;
        const double hardwareFrequency=hz-previous.frequencyShift;
        if (previous.frontend.referenceChannel>=0 && hz!=impl_->info.centerFrequency) {
            impl_->error="相干接收时固定双路 LO；请关闭参考通道后重新调谐"; return false;
        }
        const auto ranges=impl_->device->getFrequencyRange(SOAPY_SDR_RX,ch);
        if (!validFrequency(hardwareFrequency) || !inRanges(hardwareFrequency,ranges)) {
            impl_->error="中心频率超出所选设备的调谐范围"; return false;
        }
        bool changedGain=false;
        return impl_->transaction("SDR 调谐失败: ",[&](auto& next){
            impl_->device->setFrequency(SOAPY_SDR_RX,ch,hardwareFrequency);
            const double lo=impl_->device->getFrequency(SOAPY_SDR_RX,ch);
            next.centerFrequency=lo+previous.frequencyShift;
            if (!validFrequency(lo) || !inRanges(lo,ranges) || !validReceiveFrequency(next.centerFrequency) ||
                !next.airspy.supportsRf(next.centerFrequency))
                throw std::runtime_error("驱动返回无效的实际中心频率");
            if (!(next.centerFrequency>=request.minimum && next.centerFrequency<=request.maximum))
                throw std::runtime_error("实际中心频率使目标通带越界");
            if (request.gainForCenter) if (const auto db=request.gainForCenter(next.centerFrequency)) {
                const auto limit=impl_->device->getGainRange(SOAPY_SDR_RX,ch);
                if (previous.automaticGain || previous.directSampling || !std::isfinite(*db)
                    || !(*db>=limit.minimum() && *db<=limit.maximum())) throw std::runtime_error("频段增益超出范围");
                changedGain=true;
                impl_->device->setGain(SOAPY_SDR_RX,ch,*db);
                impl_->readGain(next);
            }
        },[&]{
            const double old=previous.centerFrequency-previous.frequencyShift;
            impl_->device->setFrequency(SOAPY_SDR_RX,ch,old);
            const auto actual=impl_->device->getFrequency(SOAPY_SDR_RX,ch);
            return (!changedGain || impl_->restoreGain()) && std::abs(actual-old)<.01;
        });
    } catch (const std::exception& exception) { impl_->error=std::string("SDR 调谐失败: ")+exception.what(); }
    catch (...) { impl_->error="SDR 调谐失败：驱动抛出未知异常"; }
#else
    (void)request;
#endif
    return false;
}

bool SoapySource::setNextPps(std::int64_t ns) {
    std::lock_guard lock(impl_->mutex);
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try { if (impl_->open && !impl_->active && impl_->capabilities.ppsEpoch) {
        impl_->device->setHardwareTime(ns,"PPS"); return true;
    }} catch(const std::exception& e) {impl_->error=e.what();return false;}
#endif
    (void)ns; impl_->error="设备不支持下一 PPS 沿设时或正在接收"; return false;
}
bool SoapySource::setGain(double db) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
    if (!std::isfinite(db)) { impl_->error = "接收增益无效"; return false; }
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        if (impl_->settings.automaticGain) { impl_->error = "请先关闭硬件自动增益，再调整手动增益"; return false; }
        if (!impl_->capabilities.gainSupported || impl_->settings.directSampling != 0) {
            impl_->error = "当前设备或采样模式不支持手动增益";
            return false;
        }
        const auto range = impl_->device->getGainRange(SOAPY_SDR_RX, impl_->settings.frontend.channel);
        if (!(db>=range.minimum() && db<=range.maximum())) { impl_->error = "增益超出所选设备的支持范围"; return false; }
        return impl_->transaction("SDR 增益设置失败: ",[&](auto& next){
            impl_->device->setGain(SOAPY_SDR_RX,next.frontend.channel,db);
            impl_->readGain(next);
        },[&]{ return impl_->restoreGain(); });
    } catch (const std::exception& exception) {
        impl_->error = std::string("SDR 增益设置失败: ") + exception.what();
    } catch (...) { impl_->error = "SDR 增益设置失败：驱动抛出未知异常"; }
#endif
    return false;
}

bool SoapySource::setFrequencyCorrection(double ppm) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
    if (!std::isfinite(ppm) || std::abs(ppm) > 1000.0) { impl_->error = "PPM 校正必须在 -1000 到 1000 之间"; return false; }
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        if (!impl_->device->hasFrequencyCorrection(SOAPY_SDR_RX, impl_->settings.frontend.channel)) {
            if (std::abs(ppm) > 1.0e-9) { impl_->error = "所选设备不支持 PPM 频率校正"; return false; }
        } else {
            const auto ch=impl_->settings.frontend.channel;
            return impl_->transaction("SDR PPM 设置失败: ",[&](auto& next){
                impl_->device->setFrequencyCorrection(SOAPY_SDR_RX,ch,ppm);
                next.frequencyCorrection=impl_->device->getFrequencyCorrection(SOAPY_SDR_RX,ch);
                if (!(std::abs(next.frequencyCorrection)<=1000))
                    throw std::runtime_error("驱动返回的 PPM 超出范围");
            },[&]{
                const double before=impl_->settings.frequencyCorrection;
                impl_->device->setFrequencyCorrection(SOAPY_SDR_RX,ch,before);
                return std::abs(impl_->device->getFrequencyCorrection(SOAPY_SDR_RX,ch)-before)<1e-6;
            });
        }
        impl_->settings.frequencyCorrection = ppm;
        impl_->error.clear(); return true;
    } catch (const std::exception& exception) {
        impl_->error = std::string("SDR PPM 设置失败: ") + exception.what();
    } catch (...) { impl_->error = "SDR PPM 设置失败：驱动抛出未知异常"; }
#endif
    return false;
}

bool SoapySource::setAutomaticGain(bool enabled) {
    (void)enabled;
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        if (impl_->settings.directSampling != 0) { impl_->error = "直接采样模式无调谐器 AGC"; return false; }
        if (!impl_->device->hasGainMode(SOAPY_SDR_RX, impl_->settings.frontend.channel)) {
            if (enabled) { impl_->error = "所选设备不支持硬件自动增益"; return false; }
        } else {
            const auto ch=impl_->settings.frontend.channel;
            const bool previous=impl_->settings.automaticGain;
            return impl_->transaction("SDR 自动增益设置失败: ",[&](auto& next) {
                impl_->device->setGainMode(SOAPY_SDR_RX,ch,enabled);
                next.automaticGain=impl_->device->getGainMode(SOAPY_SDR_RX,ch);
                if (next.automaticGain!=enabled) throw std::runtime_error("设备未应用请求的自动增益模式");
                if (!enabled) impl_->readGain(next);
            },[&] {
                impl_->device->setGainMode(SOAPY_SDR_RX,ch,previous);
                return impl_->device->getGainMode(SOAPY_SDR_RX,ch)==previous &&
                       (previous || impl_->restoreGain());
            });
        }
        impl_->settings.automaticGain = enabled;
        impl_->error.clear(); return true;
    } catch (const std::exception& exception) {
        impl_->error = std::string("SDR 自动增益设置失败: ") + exception.what();
    } catch (...) { impl_->error = "SDR 自动增益设置失败：驱动抛出未知异常"; }
#endif
    return false;
}

bool SoapySource::setAntenna(const std::string& antenna) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    const auto& antennas = impl_->capabilities.antennas;
    if (std::find(antennas.begin(), antennas.end(), antenna) == antennas.end()) {
        impl_->error = "设备未声明支持该天线接口";
        return false;
    }
    const auto previous = impl_->settings.frontend.antenna;
    try {
        impl_->device->setAntenna(SOAPY_SDR_RX, impl_->settings.frontend.channel, antenna);
        auto actual = impl_->device->getAntenna(SOAPY_SDR_RX, impl_->settings.frontend.channel);
        if (actual.empty()) throw std::runtime_error("驱动未返回天线接口");
        impl_->settings.frontend.antenna = std::move(actual);
        impl_->error.clear();
        return true;
    } catch (const std::exception& exception) {
        impl_->error = std::string("设备天线设置失败: ") + exception.what();
    } catch (...) {
        impl_->error = "设备天线设置失败";
    }
    if (!previous.empty()) {
        try { impl_->device->setAntenna(SOAPY_SDR_RX, impl_->settings.frontend.channel, previous); } catch (...) {}
    }
#else
    (void)antenna;
#endif
    return false;
}

bool SoapySource::setHardwareBandwidth(double hz) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    if (!impl_->capabilities.supportsBandwidth(hz)) {
        impl_->error = "设备未声明支持该硬件带宽";
        return false;
    }
    try {
        impl_->device->setBandwidth(SOAPY_SDR_RX, impl_->settings.frontend.channel, hz);
        impl_->settings.frontend.bandwidthHz = readBandwidth(impl_->device, impl_->settings.frontend.channel);
        impl_->requestedBandwidth = hz;
        impl_->error.clear();
        return true;
    } catch (const std::exception& exception) {
        impl_->error = std::string("设备带宽设置失败: ") + exception.what();
    } catch (...) {
        impl_->error = "设备带宽设置失败";
    }
    // Use the previous request for rollback. A driver can report a rounded
    // filter width that its setter does not accept as a preset.
    const double fallback = impl_->requestedBandwidth >= 0.0
        ? impl_->requestedBandwidth : impl_->settings.frontend.bandwidthHz;
    if (impl_->capabilities.supportsBandwidth(fallback)) {
        try { impl_->device->setBandwidth(SOAPY_SDR_RX, impl_->settings.frontend.channel, fallback); } catch (...) {}
    }
#else
    (void)hz;
#endif
    return false;
}

bool SoapySource::setGainStage(const std::string& name, double db) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    const auto* stage = findGainStage(impl_->capabilities, name);
    if (!stage || !std::isfinite(db) || db < stage->range.minimum || db > stage->range.maximum
        || impl_->settings.automaticGain || impl_->settings.directSampling != 0) {
        impl_->error = "当前接收模式不允许该增益级或增益值";
        return false;
    }
    if (!impl_->settings.frontend.gainStages.contains(name)) {
        impl_->error="驱动未返回增益级状态"; return false;
    }
    return impl_->transaction("设备增益级设置失败: ",[&](auto& next){
        impl_->device->setGain(SOAPY_SDR_RX, next.frontend.channel, name, db);
        impl_->readGain(next);
    },[&]{ return impl_->restoreGain(); });
#else
    (void)name;
    (void)db;
#endif
    return false;
}

bool SoapySource::setDeviceOption(const std::string& key, const std::string& value) {
    (void)key; (void)value;
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    try {
        if (key == "direct_samp" && impl_->active.load(std::memory_order_acquire))
            throw std::runtime_error("请停止接收后再切换采样模式");
        if (key == "offset_tune" && !impl_->capabilities.offsetTuningSupported)
            throw std::runtime_error("当前设备不支持偏移调谐");
        if (key == "offset_tune" && impl_->settings.directSampling != 0) {
            if (!optionBoolean(value)) return true; // Already disabled on entering direct sampling.
            throw std::runtime_error("直接采样模式无偏移调谐");
        }
        const auto previousMode = std::to_string(impl_->settings.directSampling);
        if (key != "direct_samp" || value == previousMode) {
            applyOption(impl_->device, impl_->settings, key, value);
            impl_->error.clear();
            return true;
        }
        auto* device = impl_->device;
        const bool disableOffset = value != "0" && impl_->settings.offsetTuning;
        const double shift = impl_->settings.frequencyShift;
        const double previousLo = impl_->info.centerFrequency - shift;
        if (disableOffset) applyOption(device, impl_->settings, "offset_tune", "false");
        try {
            applyOption(device, impl_->settings, key, value);
            auto ranges = readFrequencyRanges(device, impl_->settings.frontend.channel);
            double lo = previousLo;
            if (!ranges.empty() && !supportsValue(lo, {}, ranges)) {
                // Keep the current RF if possible. When the two receive bands
                // do not overlap, start in the nearest supported band.
                double closestDistance = std::numeric_limits<double>::infinity();
                for (const auto& range : ranges) {
                    const double minimum = std::max(range.minimum, 1.0 - shift);
                    const double maximum = std::min(range.maximum, 9999999999.0 - shift);
                    if (maximum < minimum) continue;
                    const double candidate = std::clamp(previousLo, minimum, maximum);
                    if (std::abs(candidate - previousLo) < closestDistance) {
                        lo = candidate;
                        closestDistance = std::abs(candidate - previousLo);
                    }
                }
                if (!std::isfinite(closestDistance)) throw std::runtime_error("新采样模式超出变频器的有效频段");
            }
            device->setFrequency(SOAPY_SDR_RX, impl_->settings.frontend.channel, lo);
            const double actual = device->getFrequency(SOAPY_SDR_RX, impl_->settings.frontend.channel) + shift;
            if (!validFrequency(actual) || actual < 1.0 || actual >= 1.0e10)
                throw std::runtime_error("设备返回无效的中心频率");
            impl_->settings.centerFrequency = impl_->info.centerFrequency = actual;
            impl_->capabilities.frequencyRanges = std::move(ranges);
        } catch (...) {
            try { applyOption(device, impl_->settings, key, previousMode); } catch (...) {}
            if (disableOffset) {
                try { applyOption(device, impl_->settings, "offset_tune", "true"); } catch (...) {}
            }
            try { device->setFrequency(SOAPY_SDR_RX, impl_->settings.frontend.channel, previousLo); } catch (...) {}
            throw;
        }
        impl_->error.clear(); return true;
    } catch (const std::exception& exception) {
        impl_->error = std::string("设备选项设置失败: ") + exception.what();
    } catch (...) { impl_->error = "设备选项设置失败：驱动抛出未知异常"; }
#endif
    return false;
}

bool SoapySource::setFrequencyShift(double hz) {
    if (impl_->settings.frontend.referenceChannel>=0) return false;
    std::lock_guard lock(impl_->mutex);
    if (!impl_->open) return false;
    if (!std::isfinite(hz) || std::abs(hz) > 9999999999.0) { impl_->error = "变频器频移无效"; return false; }
    if (impl_->settings.airspy.spyVerter) { impl_->error = "请先关闭 SpyVerter 模式再设置外置频移"; return false; }
    if (hz == impl_->settings.frequencyShift) return true;
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    const double oldHardware = impl_->info.centerFrequency - impl_->settings.frequencyShift;
    const double hardwareFrequency = impl_->info.centerFrequency - hz;
    try {
        if (!validFrequency(hardwareFrequency)
            || !inRanges(hardwareFrequency, impl_->device->getFrequencyRange(SOAPY_SDR_RX, impl_->settings.frontend.channel))) {
            impl_->error = "应用频移后的设备频率超出调谐范围"; return false;
        }
        impl_->device->setFrequency(SOAPY_SDR_RX, impl_->settings.frontend.channel, hardwareFrequency);
        const double actual = impl_->device->getFrequency(SOAPY_SDR_RX, impl_->settings.frontend.channel) + hz;
        if (!validFrequency(actual)) throw std::runtime_error("设备返回无效的实际中心频率");
        impl_->settings.frequencyShift = hz;
        impl_->settings.centerFrequency = impl_->info.centerFrequency = actual;
        impl_->error.clear(); return true;
    } catch (const std::exception& exception) {
        try { impl_->device->setFrequency(SOAPY_SDR_RX, impl_->settings.frontend.channel, oldHardware); } catch (...) {}
        impl_->error = std::string("变频器频移设置失败: ") + exception.what();
    } catch (...) {
        try { impl_->device->setFrequency(SOAPY_SDR_RX, impl_->settings.frontend.channel, oldHardware); } catch (...) {}
        impl_->error = "变频器频移设置失败：驱动抛出未知异常";
    }
#endif
    return false;
}

} // namespace sdrx
