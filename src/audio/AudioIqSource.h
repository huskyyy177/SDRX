#pragma once

#include "core/LocalIqSettings.h"
#include "core/SampleSource.h"

#include <memory>

namespace sdrx {

struct AudioIqEndpoint { std::string id; std::string label; };

class AudioIqSource final : public ISampleSource {
public:
    AudioIqSource(AudioIqKind kind, AudioIqSettings settings, double centerHz);
    ~AudioIqSource() override;
    static std::vector<AudioIqEndpoint> enumerate(AudioIqKind kind);
    const SourceInfo& info() const override { return info_; }
    bool start(std::string* error) override;
    void requestStop() override;
    void stop() override;
    std::ptrdiff_t read(cf32* dst, std::size_t count) override;
    bool setCenterFrequency(double hz) override;
    double frequencyCorrectionPpm() const override;
    bool ready() const override;
    std::optional<SampleGap> lastReadGap() const override;
    std::uint64_t droppedSamples() const override;
    std::string lastError() const override;

private:
    struct Impl;
    const AudioIqKind kind_;
    const AudioIqSettings settings_;
    SourceInfo info_;
    std::unique_ptr<Impl> impl_;
};

} // namespace sdrx
