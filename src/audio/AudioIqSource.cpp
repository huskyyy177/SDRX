#include "audio/AudioIqSource.h"
#include "audio/AudioDeviceIdentity.h"
#include "audio/FuncubeControl.h"
#include "core/IqQueue.h"

#include <QByteArray>
#include <QString>
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace sdrx {
namespace {

const char* sourceName(AudioIqKind kind) {
    switch (kind) {
    case AudioIqKind::FuncubePro: return "FUNcube Dongle Pro";
    case AudioIqKind::FuncubePlus: return "FUNcube Dongle Pro+";
    default: return "声卡基带输入";
    }
}

int captureRate(AudioIqKind kind, int configured) {
    if (kind == AudioIqKind::FuncubePro) return 96000;
    if (kind == AudioIqKind::FuncubePlus) return 192000;
    return configured;
}

bool endpointMatches(const char* input, AudioIqKind kind) {
    if (kind == AudioIqKind::SoundCard) return true;
    const auto name = QString::fromUtf8(input).toLower();
    const bool plus = name.contains('+') || name.contains("plus") || name.contains("v2.0");
    return name.contains("funcube") && ((kind == AudioIqKind::FuncubePlus) == plus);
}

bool stereoEndpoint(ma_context& context, const ma_device_id& id) {
    ma_device_info info{};
    if (ma_context_get_device_info(&context, ma_device_type_capture, &id, &info) != MA_SUCCESS
        || info.nativeDataFormatCount == 0) return true; // Check the opened format if probing is unavailable.
    return std::any_of(info.nativeDataFormats, info.nativeDataFormats + info.nativeDataFormatCount,
        [](const auto& format) { return format.channels == 2 || format.channels == 0; });
}

std::int64_t nowMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct CaptureContext {
    ma_context context{};
    bool usable = ma_context_init(nullptr, 0, nullptr, &context) == MA_SUCCESS;
    ~CaptureContext() { if (usable) ma_context_uninit(&context); }
};
} // namespace

struct AudioIqSource::Impl {
    std::unique_ptr<CaptureContext> context;
    ma_device device{};
    bool initialized = false;
    bool swap = false;
    FuncubeControl funcube;
    IqQueue queue{32768};
    std::mutex mutex;
    std::atomic<bool> stopping{true};
    std::atomic<bool> ready{false};
    std::atomic<std::int64_t> lastInputMs{0};
    std::atomic<std::uint64_t> dropped{0};
    mutable std::mutex errorMutex;
    std::string error;

    void setError(std::string message) {
        const std::lock_guard lock(errorMutex);
        error = std::move(message);
    }
    std::string errorText() const {
        const std::lock_guard lock(errorMutex);
        return error;
    }

    static void capture(ma_device* device, void*, const void* input, ma_uint32 frames) {
        auto& self = *static_cast<Impl*>(device->pUserData);
        if (!input || self.stopping.load()) return;
        const auto* src = static_cast<const float*>(input);
        const std::lock_guard lock(self.mutex);
        std::array<cf32, 1024> buffer{};
        const auto clean = [](float v) { return std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f; };
        const unsigned first = self.swap ? 1 : 0;
        while (frames) {
            const auto count = std::min<std::size_t>(frames, buffer.size());
            for (std::size_t i = 0; i < count; ++i) buffer[i] = {clean(src[2 * i + first]), clean(src[2 * i + 1 - first])};
            const auto written = self.queue.write(buffer.data(), count);
            self.dropped.fetch_add(count - written);
            src += count * 2;
            frames -= static_cast<ma_uint32>(count);
        }
        self.lastInputMs.store(nowMillis());
        self.ready.store(true);
    }
};

AudioIqSource::AudioIqSource(AudioIqKind kind, AudioIqSettings settings, double centerHz)
    : kind_(kind), settings_(std::move(settings)),
      info_{sourceName(kind), kind == AudioIqKind::SoundCard ? "audio_iq" : (kind == AudioIqKind::FuncubePro ? "funcube" : "funcube_plus"),
            static_cast<double>(captureRate(kind, settings_.sampleRate)), centerHz}, impl_(std::make_unique<Impl>()) {}
AudioIqSource::~AudioIqSource() { stop(); }

std::vector<AudioIqEndpoint> AudioIqSource::enumerate(AudioIqKind kind) {
    CaptureContext context;
    ma_device_info* inputs = nullptr;
    ma_uint32 count = 0;
    std::vector<AudioIqEndpoint> endpoints;
    if (!context.usable || ma_context_get_devices(&context.context, nullptr, nullptr, &inputs, &count) != MA_SUCCESS) return endpoints;
    // Explicit selection also covers localized and generic USB audio names.
    // Put recognized FUNcube names first, followed by other stereo inputs.
    for (const bool preferred : {true, false}) {
        for (ma_uint32 i = 0; i < count; ++i) {
            if (endpointMatches(inputs[i].name, kind) == preferred && stereoEndpoint(context.context, inputs[i].id))
                endpoints.push_back({audioEndpointKey(context.context.backend, inputs[i].id), inputs[i].name});
        }
    }
    return endpoints;
}

bool AudioIqSource::start(std::string* error) {
    stop();
    auto& self = *impl_;
    const auto fail = [&](std::string message) {
        stop();
        if (error) *error = message;
        self.setError(std::move(message));
        return false;
    };
    if (!validAudioIqRate(static_cast<int>(info_.sampleRate))) return fail("声卡 I/Q 采样率无效");
    self.context = std::make_unique<CaptureContext>();
    if (!self.context->usable) return fail("无法初始化声卡输入");
    ma_device_config config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_f32;
    config.capture.channels = 2;
    config.sampleRate = static_cast<ma_uint32>(info_.sampleRate);
    config.dataCallback = &Impl::capture;
    config.pUserData = &self;
    config.performanceProfile = ma_performance_profile_low_latency;
    config.wasapi.noAutoConvertSRC = MA_TRUE;
    ma_device_id selected{};
    if (kind_ != AudioIqKind::SoundCard || !settings_.inputId.empty()) {
        ma_device_info* inputs = nullptr;
        ma_uint32 count = 0;
        auto& context = self.context->context;
        if (ma_context_get_devices(&context, nullptr, nullptr, &inputs, &count) != MA_SUCCESS)
            return fail("无法枚举声卡输入");
        for (ma_uint32 i = 0; i < count; ++i) {
            if (settings_.inputId.empty()) {
                if (!endpointMatches(inputs[i].name, kind_)) continue;
            } else if (settings_.inputId != audioEndpointKey(context.backend, inputs[i].id)) continue;
            if (config.capture.pDeviceID) return fail("检测到多个匹配的输入，请指定设备");
            selected = inputs[i].id;
            config.capture.pDeviceID = &selected;
        }
        if (!config.capture.pDeviceID) return fail(settings_.inputId.empty()
            ? "没有识别到该型号的 FUNcube 音频端点。请手动选择对应的立体声线路输入"
            : "找不到所选声卡输入，请重新选择设备");
    }
    const auto result = ma_device_init(&self.context->context, &config, &self.device);
    if (result != MA_SUCCESS) return fail(std::string("无法打开声卡输入：") + ma_result_description(result));
    self.initialized = true;
    if (self.device.capture.internalChannels != 2) return fail("IQ 输入需要双声道，请在系统中选择立体声线路输入");
    if (self.device.capture.internalSampleRate != config.sampleRate)
        return fail("声卡的实际采样率与所选 I/Q 速率不同，请在系统录音设备属性中匹配采样率");
    if (kind_ != AudioIqKind::SoundCard) {
        std::string detail;
        if (!self.funcube.open(kind_, detail)) return fail(detail);
        if (!self.funcube.configure(settings_)) return fail("FUNcube 拒绝了增益或 Bias-T 参数");
        if (!setCenterFrequency(info_.centerFrequency)) return fail(self.errorText());
    }
    self.swap = settings_.swapIq;
    self.dropped.store(0);
    self.queue.reset();
    self.setError({});
    self.lastInputMs.store(nowMillis());
    self.stopping.store(false);
    if (ma_device_start(&self.device) != MA_SUCCESS) return fail("声卡输入启动失败");
    return true;
}

void AudioIqSource::requestStop() { impl_->stopping.store(true); }
void AudioIqSource::stop() {
    requestStop();
    auto& self = *impl_;
    if (self.initialized) { ma_device_uninit(&self.device); self.initialized = false; }
    self.context.reset();
    self.funcube.close();
    self.ready.store(false);
}

std::ptrdiff_t AudioIqSource::read(cf32* dst, std::size_t count) {
    if (impl_->stopping.load()) return 0;
    if (nowMillis() - impl_->lastInputMs.load() > 3500) {
        impl_->ready.store(false);
        impl_->setError("声卡基带输入停止，请检查输入设备");
        return -1;
    }
    const std::lock_guard lock(impl_->mutex);
    return static_cast<std::ptrdiff_t>(impl_->queue.read(dst, count));
}

bool AudioIqSource::setCenterFrequency(double hz) {
    if (!std::isfinite(hz) || hz < 1 || hz >= 1e10) return false;
    if (kind_ != AudioIqKind::SoundCard) {
        const double corrected = hz * (1.0 + settings_.ppm * 1.0e-6);
        if (corrected < 1.0 || corrected > 0xffffffffu) return false;
        if (impl_->initialized && !impl_->funcube.tune(static_cast<std::uint32_t>(std::llround(corrected)))) {
            impl_->setError("FUNcube 调谐失败，目标可能超出该型号的频段");
            return false;
        }
        const std::lock_guard lock(impl_->mutex);
        impl_->queue.reset();
    }
    info_.centerFrequency = hz;
    return true;
}

bool AudioIqSource::ready() const { return impl_->ready.load() && !impl_->stopping.load(); }
std::optional<SampleGap> AudioIqSource::lastReadGap() const {return impl_->queue.lastGap();}
std::uint64_t AudioIqSource::droppedSamples() const { return impl_->dropped.load(); }
double AudioIqSource::frequencyCorrectionPpm() const { return kind_ == AudioIqKind::SoundCard ? 0.0 : settings_.ppm; }
std::string AudioIqSource::lastError() const { return impl_->errorText(); }

} // namespace sdrx
