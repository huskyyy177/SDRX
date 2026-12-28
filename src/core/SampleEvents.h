#pragma once

#include "core/Types.h"
#include <optional>
#include <string>

namespace sdrx {
// A discontinuity precedes the first sample returned with it. Known losses
// remain useful when the same boundary also contains an unmeasurable loss.
enum class Gap : std::uint32_t {
    Device=1, LocalQueue=2, RemoteFrame=4, SenderRestart=8, NetworkPacket=16,
    Clock=32, Retune=64, Reconfigure=128, Playback=256, DspQueue=512,
    Recorder=1024, Display=2048, Rate=4096
};
struct SampleGap {
    std::uint32_t reasons=0;
    std::uint64_t samples=0, frames=0;
    bool unknown=false;
    explicit operator bool() const { return reasons!=0; }
    bool has(Gap cause) const { return (reasons & std::uint32_t(cause))!=0; }
    void add(Gap cause, std::optional<std::uint64_t> count=std::nullopt, std::uint64_t missingFrames=0) {
        reasons|=std::uint32_t(cause);
        if (count) samples+=*count; else unknown=true;
        frames+=missingFrames;
    }
    void merge(const SampleGap& other) {
        reasons|=other.reasons; samples+=other.samples; frames+=other.frames; unknown|=other.unknown;
    }
    std::string names() const {
        std::string out;
        auto append=[&](Gap reason,const char* text) {
            if (has(reason)) { if (!out.empty()) out+='|'; out+=text; }
        };
        append(Gap::Device,"device_overflow"); append(Gap::LocalQueue,"source_queue");
        append(Gap::RemoteFrame,"remote_frame"); append(Gap::SenderRestart,"sender_restart");
        append(Gap::NetworkPacket,"network_packet"); append(Gap::Clock,"clock_jump");
        append(Gap::Retune,"retune"); append(Gap::Reconfigure,"reconfigure");
        append(Gap::Playback,"playback"); append(Gap::DspQueue,"dsp_queue");
        append(Gap::Recorder,"recorder_queue"); append(Gap::Display,"display");
        append(Gap::Rate,"sample_rate");
        return out;
    }
};
struct TuneStatus {
    bool network=false,pending=false,estimated=false;
    double roundTripMs=-1,settleMs=-1;
    std::uint64_t discarded=0,unknownPackets=0,restarts=0;
    std::string state() const {
        if (!network) return "local";
        if (pending) return "pending";
        return estimated ? "estimated" : "confirmed";
    }
};
struct InputLoss {
    std::uint64_t repairedShards=0, lostFrames=0, lostFrameSamples=0, unknownFrames=0;
    std::uint64_t restarts=0, queueDropped=0;
};
struct RfBlockState {
    double centerHz=0, ppm=0;
    std::optional<std::int64_t> deviceTimeNs;
    std::optional<std::uint64_t> sourceIndex{};
    std::uint64_t sequence=0, revision=0;
    SampleGap gap{};
    std::optional<double> gainDb{};
    IqProcessing processing{};
    bool indexExact=true, automaticGain=false;
    // UTC and device clocks have independent epochs. Either may be absent.
    std::optional<std::int64_t> captureUtcNs{};
    bool estimatedUtc=false,estimatedTuning=false;
    // Position in the current input file, distinct from a recording's UTC.
    std::optional<std::int64_t> playbackNs{};
};
} // namespace sdrx
