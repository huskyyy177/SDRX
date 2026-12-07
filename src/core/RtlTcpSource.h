#pragma once

#include "core/RtlTcpSettings.h"
#include "core/SampleSource.h"
#include "core/SpscRingBuffer.h"
#include <memory>

class QThread;

namespace sdrx {

// A receive-only client for the standard RTL0 / unsigned IQ rtl_tcp protocol.
// Socket and DNS state belong to a Qt worker. Engine read() never waits on I/O.
class RtlTcpSource final : public ISampleSource {
public:
    RtlTcpSource(RtlTcpSettings settings, double centerFrequency);
    ~RtlTcpSource() override;

    const SourceInfo& info() const override { return info_; }
    bool start(std::string* error = nullptr) override;
    void requestStop() override;
    void stop() override;
    std::ptrdiff_t read(cf32* dst, std::size_t maxSamples) override;
    bool setCenterFrequency(double hz) override;
    bool setFrequencyCorrection(double ppm) override;
    bool ready() const override { return ready_.load(std::memory_order_acquire); }
    std::uint64_t droppedSamples() const override { return dropped_.load(std::memory_order_relaxed); }
    double frequencyCorrectionPpm() const override { return requestedPpm_.load(); }
    std::string lastError() const override;

private:
    void receive();
    void fail(std::string message);

    RtlTcpSettings settings_;
    SourceInfo info_;
    std::unique_ptr<QThread> worker_;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> failed_{false};
    std::atomic<int> requestedPpm_{0};
    std::atomic<std::uint32_t> requestedFrequency_{0};
    std::atomic<std::uint64_t> dropped_{0};
    SpscRingBuffer<cf32> queue_{131072};
    // Retunes discard already queued blocks. Serialize queue reset with both ends.
    std::mutex queueMutex_;
    mutable std::mutex errorMutex_;
    std::string error_;
};

} // namespace sdrx
