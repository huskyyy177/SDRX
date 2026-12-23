#pragma once

#include "core/ReceiverTiming.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sdrx {

struct MonitorStats {
    double bufferMs=0, correctionPpm=0;
    std::uint64_t refills=0;
    bool running=false;
    double headroomMs=0;
    LatencyStats callback;
    std::int64_t lastUnderrunNs=0;
};

class AudioOutput {
public:
    AudioOutput();
    ~AudioOutput();

    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    struct Device { std::string id; std::string name; };
    static std::vector<Device> playbackDevices();
    // Change the endpoint while the receiver is stopped.
    void selectDevice(const std::string& id);

    // Playback uses interleaved float PCM; supports mono or stereo.
    bool start(double sampleRate = 48000.0, unsigned channels = 2, int latencyMs = 80);
    void stop();
    void discardBuffered();
    void setLatency(int latencyMs);

    // count and the return value are float sample counts, not PCM frame counts.
    // Partial frames are rejected; a short write always contains complete frames.
    std::size_t push(const float* samples, std::size_t count, std::int64_t inputNs=0);

    bool running() const;
    double sampleRate() const;
    unsigned channels() const;
    std::uint64_t underruns() const;
    double bufferFillMs() const;
    MonitorStats monitorStats() const;
    std::string deviceName() const;
    std::string lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sdrx
