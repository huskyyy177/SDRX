// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "analysis/AudioStream.h"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace sdrx {

struct AnalysisEndpoint { std::string id,name; };
struct AnalysisInputOptions {
    enum class Kind { Receiver, File, Capture, Loopback, Udp, Reference };
    enum class Pair { Stereo, RightVsLeft, Original };
    Kind kind=Kind::Receiver;
    Pair pair=Pair::Stereo;
    std::filesystem::path file;
    std::string device;
    unsigned rate=48000, port=7356, left=0, right=1;
    bool exclusive=false, allowLan=false, pcm16=false, loop=false;
};

// One producer only, completely separate from the receiver PCM and monitor.
// The callback selects two channels but never writes into the playback graph.
class AnalysisInput {
public:
    explicit AnalysisInput(AnalysisInputOptions options);
    ~AnalysisInput();
    static std::vector<AnalysisEndpoint> devices(bool loopback);
    const AnalysisInputOptions& options() const;
    unsigned rate() const;
    unsigned channels() const;
    double duration() const;
    double position() const;
    bool ended() const;
    std::string error() const;
    void start(std::shared_ptr<audio::AudioStream> sink);
    void stop();
    bool seek(double seconds); // only while stopped
    // Offline reader for a stopped file. Each call reads at most one packet.
    unsigned readFile(audio::Packet& packet,unsigned count=audio::Packet::capacity);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sdrx
