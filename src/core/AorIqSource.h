#pragma once

#include "core/LocalIqSettings.h"
#include "core/SampleSource.h"

#include <memory>

namespace sdrx {

struct AorIqCapabilities {
    std::string model;
    std::vector<int> sampleRates;
    std::vector<int> antennas;
    std::vector<int> attenuators;
    std::uint64_t minimumHz = 1;
    std::uint64_t maximumHz = 0;
};

class AorIqSource final : public ISampleSource {
public:
    AorIqSource(AorIqSettings settings, double centerHz);
    ~AorIqSource() override;
    static AorIqCapabilities probe(int serialPort, std::string* error);
    const SourceInfo& info() const override { return info_; }
    bool start(std::string* error) override;
    void requestStop() override;
    void stop() override;
    std::ptrdiff_t read(cf32* dst, std::size_t count) override;
    bool setCenterFrequency(double hz) override;
    bool ready() const override;
    std::optional<SampleGap> lastReadGap() const override;
    std::uint64_t droppedSamples() const override;
    std::string lastError() const override;
private:
    struct Impl;
    const AorIqSettings settings_;
    SourceInfo info_;
    std::unique_ptr<Impl> impl_;
};

} // namespace sdrx
