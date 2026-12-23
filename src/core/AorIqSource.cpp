#include "core/AorIqSource.h"
#include "core/IqQueue.h"

#include <QCoreApplication>
#include <QLibrary>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace sdrx {
namespace {

// C ABI used by the vendor's optional Windows x64 AOR IQ frontend.
struct IqPair { float i; float q; };
struct Transfer { void* device; void* context; const IqPair* samples; int count; };
template <std::size_t N> struct Selectable { std::uint32_t active; std::uint8_t options[N]; };
using IqCallback = int (*)(Transfer*);

std::int64_t nowMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <std::size_t N>
void readOptions(Selectable<N>& options, std::vector<int>& values) {
    for (std::size_t i = 0; i < N; ++i)
        if (options.options[i]) values.push_back(static_cast<int>(i));
}

struct Driver {
    QLibrary library{QCoreApplication::applicationDirPath() + QStringLiteral("/aor_iq.dll")};
    void* device = nullptr;
    int (*open)(void**) = nullptr;
    int (*close)(void*) = nullptr;
    int (*start)(void*, IqCallback, void*) = nullptr;
    int (*stop)(void*) = nullptr;
    int (*serial)(std::uint32_t) = nullptr;
    int (*getRates)(void*, std::uint32_t*, std::uint32_t) = nullptr;
    int (*setRate)(void*, std::uint32_t) = nullptr;
    int (*setFrequency)(void*, std::uint64_t) = nullptr;
    int (*getFrequencyRange)(void*, std::uint64_t*, std::uint64_t*) = nullptr;
    const char* (*getModel)(void*) = nullptr;
    int (*getAntennas)(void*, Selectable<3>*) = nullptr;
    int (*getAttenuators)(void*, Selectable<5>*) = nullptr;
    int (*setAntenna)(void*, std::uint32_t) = nullptr;
    int (*setAttenuator)(void*, std::uint32_t) = nullptr;
    bool streaming = false;

    ~Driver() {
        if (device && streaming) stop(device);
        if (device) close(device);
        library.unload();
    }

    template <class Function> bool resolve(Function& target, const char* name) {
        target = reinterpret_cast<Function>(library.resolve(name));
        return target != nullptr;
    }

    bool connect(int port, std::string& error) {
#ifndef _WIN32
        (void)port;
        error = "AOR IQ 接收目前需要 Windows x64";
        return false;
#else
        if (!library.load()) {
            error = "缺少 AOR 厂商的 aor_iq.dll 或其运行时依赖";
            return false;
        }
        if (!resolve(open, "aor_open") || !resolve(close, "aor_close") || !resolve(start, "aor_start")
            || !resolve(stop, "aor_stop")
            || !resolve(getRates, "aor_get_samplerates") || !resolve(setRate, "aor_set_samplerate")
            || !resolve(setFrequency, "aor_set_frequency") || !resolve(getFrequencyRange, "aor_get_frequency_range")
            || !resolve(getModel, "aor_get_modelname") || !resolve(getAntennas, "aor_get_antenna_config")
            || !resolve(getAttenuators, "aor_get_amp_attenuator_config") || !resolve(setAntenna, "aor_set_antenna")
            || !resolve(setAttenuator, "aor_set_amp_attenuator")) {
            error = "aor_iq.dll 版本与 SDRX 所用接收接口不兼容";
            return false;
        }
        if (port < 0 || port > 256 || (port != 0 && (!resolve(serial, "aor_set_serial_port")
            || serial(static_cast<std::uint32_t>(port)) != 0))) {
            error = "AOR IQ 串口设置失败";
            return false;
        }
        void* opened = nullptr;
        if (open(&opened) != 0 || !opened) {
            error = "未找到可用的 AOR IQ 设备，请检查 USB、串口及驱动";
            return false;
        }
        device = opened;
        return true;
#endif
    }

    AorIqCapabilities capabilities() const {
        AorIqCapabilities result;
        if (const char* name = getModel(device)) result.model = name;
        std::uint32_t count = 0;
        if (getRates(device, &count, 0) == 0 && count > 0 && count <= 64) {
            std::vector<std::uint32_t> rates(count);
            if (getRates(device, rates.data(), count) == 0)
                for (const auto rate : rates)
                    if (rate >= 24000 && rate <= 100000000) result.sampleRates.push_back(static_cast<int>(rate));
        }
        getFrequencyRange(device, &result.minimumHz, &result.maximumHz);
        Selectable<3> antennas{};
        Selectable<5> attenuators{};
        if (getAntennas(device, &antennas) == 0) readOptions(antennas, result.antennas);
        if (getAttenuators(device, &attenuators) == 0) readOptions(attenuators, result.attenuators);
        return result;
    }
};
} // namespace

struct AorIqSource::Impl {
    IqQueue queue{131072};
    std::mutex mutex;
    std::unique_ptr<Driver> driver;
    AorIqCapabilities capabilities;
    std::atomic<bool> stopping{true};
    std::atomic<bool> ready{false};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::int64_t> lastIq{0};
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

    static int receive(Transfer* transfer) {
        if (!transfer || !transfer->context) return -1;
        auto& self = *static_cast<Impl*>(transfer->context);
        if (self.stopping.load()) return 0;
        if (!transfer->samples || transfer->count <= 0 || transfer->count > (1 << 24)) return 0;
        const std::lock_guard lock(self.mutex);
        const auto requested = static_cast<std::size_t>(transfer->count);
        const auto available = std::min(requested, self.queue.writeAvailable());
        std::array<cf32, 2048> block{};
        for (std::size_t offset = 0; offset < available; ) {
            const auto count = std::min(available - offset, block.size());
            for (std::size_t i = 0; i < count; ++i) {
                const auto& sample = transfer->samples[offset + i];
                block[i] = {std::isfinite(sample.i) ? sample.i : 0.0f, std::isfinite(sample.q) ? sample.q : 0.0f};
            }
            self.queue.write(block.data(), count);
            offset += count;
        }
        self.queue.drop(requested-available);
        self.dropped.fetch_add(requested - available);
        self.lastIq.store(nowMillis());
        if (available) self.ready.store(true);
        return 0;
    }
};

AorIqSource::AorIqSource(AorIqSettings settings, double centerHz)
    : settings_(std::move(settings)), info_{"AOR IQ", "aor_iq", settings_.sampleRate >= 24000 ? settings_.sampleRate : 1125000.0, centerHz},
      impl_(std::make_unique<Impl>()) {}
AorIqSource::~AorIqSource() { stop(); }

AorIqCapabilities AorIqSource::probe(int serialPort, std::string* error) {
    Driver driver;
    std::string detail;
    if (!driver.connect(serialPort, detail)) {
        if (error) *error = std::move(detail);
        return {};
    }
    auto capabilities = driver.capabilities();
    if (capabilities.sampleRates.empty() && error) *error = "AOR 设备未报告可用的 IQ 采样率";
    return capabilities;
}

bool AorIqSource::start(std::string* error) {
    stop();
    auto& self = *impl_;
    const auto fail = [&](const std::string& text) {
        stop();
        self.setError(text);
        if (error) *error = text;
        return false;
    };
    self.driver = std::make_unique<Driver>();
    std::string detail;
    if (!self.driver->connect(settings_.serialPort, detail)) return fail(detail);
    auto& driver = *self.driver;
    self.capabilities = driver.capabilities();
    const auto& caps = self.capabilities;
    if (caps.sampleRates.empty()) return fail("AOR 设备未报告可用的 IQ 采样率");
    const auto rate = settings_.sampleRate > 0 ? settings_.sampleRate : caps.sampleRates.front();
    if (std::find(caps.sampleRates.begin(), caps.sampleRates.end(), rate) == caps.sampleRates.end() || driver.setRate(driver.device, static_cast<std::uint32_t>(rate)) != 0)
        return fail("AOR 不支持所选采样率，请先检测设备");
    if (settings_.antenna >= 0 && (!(std::find(caps.antennas.begin(), caps.antennas.end(), settings_.antenna) != caps.antennas.end())
        || driver.setAntenna(driver.device, static_cast<std::uint32_t>(settings_.antenna)) != 0))
        return fail("AOR 不支持选择该天线");
    if (settings_.attenuator >= 0 && (!(std::find(caps.attenuators.begin(), caps.attenuators.end(), settings_.attenuator) != caps.attenuators.end())
        || driver.setAttenuator(driver.device, static_cast<std::uint32_t>(settings_.attenuator)) != 0))
        return fail("AOR 不支持所选前置放大或衰减模式");
    const double shift = settings_.frequencyShiftHz;
    double lowest = std::max(1.0, 1.0 + shift);
    double highest = std::min(kMaxReceiveFrequencyHz, kMaxReceiveFrequencyHz + shift);
    if (caps.maximumHz >= caps.minimumHz && caps.maximumHz > 0) {
        lowest = std::max(lowest, static_cast<double>(caps.minimumHz) + shift);
        highest = std::min(highest, static_cast<double>(caps.maximumHz) + shift);
    }
    if (lowest > highest) return fail("AOR 变频器偏移与接收机频率范围不相容");
    if (!setCenterFrequency(std::clamp(info_.centerFrequency, lowest, highest))) return fail(self.errorText());
    info_.sampleRate = rate;
    if (!caps.model.empty()) info_.name = "AOR IQ · " + caps.model;
    self.queue.reset();
    self.dropped.store(0);
    self.lastIq.store(nowMillis());
    self.setError({});
    self.stopping.store(false);
    if (driver.start(driver.device, &Impl::receive, &self) != 0) return fail("AOR IQ 串流启动失败");
    driver.streaming = true;
    return true;
}

void AorIqSource::requestStop() { impl_->stopping.store(true); }
void AorIqSource::stop() {
    requestStop();
    impl_->driver.reset();
    impl_->ready.store(false);
}

std::ptrdiff_t AorIqSource::read(cf32* dst, std::size_t count) {
    if (impl_->stopping.load()) return 0;
    if (nowMillis() - impl_->lastIq.load() > 4000) {
        impl_->ready.store(false);
        impl_->setError("AOR IQ 数据超时，请检查接收机和驱动");
        return -1;
    }
    const std::lock_guard lock(impl_->mutex);
    return static_cast<std::ptrdiff_t>(impl_->queue.read(dst, count));
}

bool AorIqSource::setCenterFrequency(double hz) {
    const auto radioHz = std::round(hz - settings_.frequencyShiftHz);
    if (!validReceiveFrequency(hz) || !validReceiveFrequency(radioHz)) {
        impl_->setError("AOR 中心频率超出范围，请检查变频器偏移");
        return false;
    }
    if (impl_->driver) {
        const auto frequency = static_cast<std::uint64_t>(radioHz);
        auto& driver = *impl_->driver;
        if (driver.setFrequency(driver.device, frequency) != 0) {
            impl_->setError("AOR 设备拒绝了该频率");
            return false;
        }
        const std::lock_guard lock(impl_->mutex);
        impl_->queue.reset();
    }
    info_.centerFrequency = radioHz + settings_.frequencyShiftHz;
    impl_->setError({});
    return true;
}

bool AorIqSource::ready() const { return impl_->ready.load() && !impl_->stopping.load(); }
std::optional<SampleGap> AorIqSource::lastReadGap() const {return impl_->queue.lastGap();}
std::uint64_t AorIqSource::droppedSamples() const { return impl_->dropped.load(); }
std::string AorIqSource::lastError() const { return impl_->errorText(); }

} // namespace sdrx
