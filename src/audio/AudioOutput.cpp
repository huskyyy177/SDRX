#include "audio/AudioOutput.h"

#include "audio/MonitorBuffer.h"

#include "audio/AudioDeviceIdentity.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

namespace sdrx {

namespace {
struct PlaybackContext {
    ma_context context{};
    bool ready = ma_context_init(nullptr, 0, nullptr, &context) == MA_SUCCESS;
    ~PlaybackContext() { if (ready) ma_context_uninit(&context); }
};

}
std::vector<AudioOutput::Device> AudioOutput::playbackDevices() {
    PlaybackContext context;
    ma_device_info* devices = nullptr;
    ma_uint32 count = 0;
    std::vector<Device> result;
    if (context.ready && ma_context_get_devices(&context.context, &devices, &count, nullptr, nullptr) == MA_SUCCESS)
        for (ma_uint32 i = 0; i < count; ++i)
            result.push_back({audioEndpointKey(context.context.backend, devices[i].id), devices[i].name});
    return result;
}
struct AudioOutput::Impl {
    std::string selectedId;
    std::unique_ptr<PlaybackContext> context;
    ma_device device{};
    // Capacity is divisible by both supported channel counts. Producer and
    // consumer advance only by whole frames, preserving left/right alignment.
    SpscRingBuffer<float> ring{32768};
    MonitorBuffer monitor;
    std::atomic<int> latencyMs{80};
    std::atomic<std::uint64_t> underruns{0};
    std::atomic<double> sampleRate{48000.0};
    std::atomic<unsigned> channels{2};
    std::atomic<bool> deviceStarted{false};
    mutable std::mutex metadataMutex;
    std::string deviceName;
    std::string lastError;

    static void dataCallback(ma_device* device, void* output, const void* input, ma_uint32 frameCount) {
        (void)input;
        auto* self = static_cast<Impl*>(device->pUserData);
        auto* out = static_cast<float*>(output);
        if (self == nullptr || out == nullptr) {
            return;
        }
        if (!self->monitor.render(self->ring, out, frameCount, device->playback.channels,
                                  device->sampleRate, self->latencyMs.load(std::memory_order_relaxed))) {
            self->underruns.fetch_add(1, std::memory_order_relaxed);
        }
    }
};

AudioOutput::AudioOutput() : impl_(std::make_unique<Impl>()) {}

void AudioOutput::selectDevice(const std::string& id) { impl_->selectedId = id; }

AudioOutput::~AudioOutput() {
    stop();
}

bool AudioOutput::start(double sampleRate, unsigned channels, int latencyMs) {
    if (!std::isfinite(sampleRate) || sampleRate < 1000.0 || sampleRate > 384000.0
        || (channels != 1 && channels != 2)) {
        std::lock_guard lock(impl_->metadataMutex);
        impl_->lastError = "音频输出需要 1 或 2 声道及 1–384 kHz 采样率";
        return false;
    }
    setLatency(latencyMs);
    if (impl_->deviceStarted) {
        if (impl_->sampleRate == sampleRate && impl_->channels == channels) return true;
        stop();
    }

    impl_->sampleRate = sampleRate;
    impl_->channels = channels;
    impl_->ring.reset();
    impl_->monitor = {};
    {
        std::lock_guard lock(impl_->metadataMutex);
        impl_->lastError.clear();
    }
    impl_->underruns.store(0, std::memory_order_relaxed);

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = channels;
    config.sampleRate = static_cast<ma_uint32>(sampleRate);
    config.dataCallback = &Impl::dataCallback;
    config.pUserData = impl_.get();
    config.performanceProfile = ma_performance_profile_low_latency;
    config.periodSizeInMilliseconds = 10;
#ifdef _WIN32
    config.wasapi.usage = ma_wasapi_usage_pro_audio;
#endif

    std::memset(&impl_->device, 0, sizeof(impl_->device));
    ma_context* context = nullptr;
    ma_device_id selected{};
    if (!impl_->selectedId.empty()) {
        impl_->context = std::make_unique<PlaybackContext>();
        context = &impl_->context->context;
        ma_device_info* devices = nullptr;
        ma_uint32 count = 0;
        if (impl_->context->ready && ma_context_get_devices(context, &devices, &count, nullptr, nullptr) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < count; ++i) {
                if (audioEndpointKey(context->backend, devices[i].id) == impl_->selectedId) {
                    selected = devices[i].id;
                    config.playback.pDeviceID = &selected;
                    break;
                }
            }
        }
        if (!config.playback.pDeviceID) {
            std::lock_guard lock(impl_->metadataMutex);
            impl_->lastError = "所选音频设备不可用，请重新选择输出";
            impl_->deviceName.clear();
            return false;
        }
    }
    const ma_result result = ma_device_init(context, &config, &impl_->device);
    if (result != MA_SUCCESS) {
        std::lock_guard lock(impl_->metadataMutex);
        impl_->lastError = std::string("音频设备初始化失败: ") + ma_result_description(result);
        return false;
    }

    {
        std::lock_guard lock(impl_->metadataMutex);
        impl_->deviceName = impl_->device.playback.name;
    }
    impl_->sampleRate = static_cast<double>(impl_->device.sampleRate);

    const ma_result startResult = ma_device_start(&impl_->device);
    if (startResult != MA_SUCCESS) {
        std::lock_guard lock(impl_->metadataMutex);
        impl_->lastError = std::string("音频设备启动失败: ") + ma_result_description(startResult);
        ma_device_uninit(&impl_->device);
        return false;
    }

    impl_->deviceStarted = true;
    return true;
}

void AudioOutput::stop() {
    if (!impl_ || !impl_->deviceStarted) {
        return;
    }
    ma_device_uninit(&impl_->device);
    impl_->deviceStarted = false;
}

void AudioOutput::setLatency(int latencyMs) {
    impl_->latencyMs.store(std::clamp(latencyMs, 20, 250), std::memory_order_relaxed);
}

std::size_t AudioOutput::push(const float* samples, std::size_t count) {
    const auto channelCount = impl_->channels.load(std::memory_order_relaxed);
    if (samples == nullptr || count % channelCount != 0) return 0;
    return impl_->ring.write(samples, count);
}

bool AudioOutput::running() const {
    return impl_->deviceStarted.load(std::memory_order_acquire);
}

double AudioOutput::sampleRate() const {
    return impl_->sampleRate.load(std::memory_order_relaxed);
}

unsigned AudioOutput::channels() const {
    return impl_->channels.load(std::memory_order_relaxed);
}

std::uint64_t AudioOutput::underruns() const {
    return impl_->underruns.load(std::memory_order_relaxed);
}

double AudioOutput::bufferFillMs() const {
    return static_cast<double>(impl_->ring.readAvailable())
        / (impl_->sampleRate.load(std::memory_order_relaxed) * impl_->channels.load(std::memory_order_relaxed)) * 1000.0;
}

std::string AudioOutput::deviceName() const {
    std::lock_guard lock(impl_->metadataMutex);
    return impl_->deviceName;
}

std::string AudioOutput::lastError() const {
    std::lock_guard lock(impl_->metadataMutex);
    return impl_->lastError;
}

} // namespace sdrx
