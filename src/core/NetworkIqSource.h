#pragma once

#include "core/NetworkIqSettings.h"
#include "core/SampleSource.h"
#include "core/IqQueue.h"

#include <memory>

class QThread;

namespace sdrx {

struct NetworkIqStatus {
    std::string device;
    std::uint64_t minFrequency = 1;
    std::uint64_t maxFrequency = 0;
    bool canTune = false;
    int minDecimation = 0;
    int maxDecimation = 0;
    int decimation = 0;
    int format = 0;
    int maxGainIndex = -1; // Unknown until DEVICE_INFO has arrived.
    std::uint64_t lostPackets = 0;
    std::uint64_t acceptedPackets = 0;
    bool hasSequence = false;
    TuneStatus tune{true,true,false};
};

// TCP and UDP sockets live in a transport thread. A negotiated sample rate is
// published before any IQ reaches the engine and stays fixed until reconnect.
class NetworkIqSource final : public ISampleSource {
public:
    NetworkIqSource(SpyServerSettings settings, double centerHz);
    NetworkIqSource(RfspaceSettings settings, double centerHz);
    ~NetworkIqSource() override;

    const SourceInfo& info() const override { return info_; }
    SourceInfo streamInfo() const override;
    double streamSampleRate() const override { return rate_.load(); }
    NetworkIqStatus status() const;
    TuneStatus tuneStatus() const override {std::lock_guard lock(mutex_);return status_.tune;}
    double lastReadCenterFrequency() const override;
    std::ptrdiff_t read(cf32* dst, std::size_t count) override;
    bool start(std::string* error) override;
    void requestStop() override { stopping_.store(true); }
    void stop() override;
    bool ready() const override { return ready_.load(); }
    std::optional<SampleGap> lastReadGap() const override { return queue_.lastGap(); }
    std::uint64_t droppedSamples() const override { return dropped_.load(); }
    std::string lastError() const override;
    bool setCenterFrequency(double hz) override;

private:
    void runSpyServer();
    void runRfspace();
    void fail(const std::string& message);
    void publish(const cf32* samples, std::size_t count, std::uint64_t center, std::uint64_t version,
                 SampleGap gap, double settlingMs, std::uint32_t sequence);
    void discard(std::size_t count);

    const bool spy_;
    const SpyServerSettings spySettings_;
    const RfspaceSettings rfSettings_;
    const SourceInfo info_;
    std::unique_ptr<QThread> worker_;
    std::atomic<bool> stopping_{true};
    std::atomic<bool> failed_{false};
    std::atomic<bool> ready_{false};
    std::atomic<double> rate_;
    std::atomic<std::uint64_t> requestedCenter_{0},tuneVersion_{0};
    std::atomic<std::uint64_t> streamCenter_{0};
    std::atomic<std::uint64_t> readCenter_{0};
    std::atomic<std::uint64_t> dropped_{0};
    std::atomic<std::uint64_t> lostPackets_{0};
    mutable std::mutex mutex_;
    NetworkIqStatus status_;
    std::string error_;
    IqQueue queue_{262144};
};

} // namespace sdrx
