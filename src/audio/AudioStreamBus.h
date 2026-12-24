#pragma once

#include "analysis/AudioStream.h"
#include "audio/MonitorGain.h"
#include "core/Vfo.h"
#include "dsp/AudioTaps.h"
#include <array>
#include <span>
#include <vector>

namespace sdrx {

// DSP-thread fan-out. All views are borrowed for one block. The independent
// sinks enqueue into their own transports, and no caller sees gain changes
// made for another sink. The analysis queue is optional even without playback.
class AudioStreamBus {
public:
    using Pcm = std::span<const float>;
    explicit AudioStreamBus(audio::AudioStream* analysis, audio::AudioStream* capture = nullptr);
    void begin(bool discontinuity);
    AudioTaps* tapsFor(int channel);
    void channel(int id, Pcm samples, bool raw, bool decoded, bool changed = false);
    Pcm route(AudioRoute route) const;

    template<class Recorder, class Network, class Playback>
    void publish(Pcm mix, AudioRoute monitor, float gain, float pan, bool changed, bool overloaded,
                 Recorder&& record, Network&& network, Playback&& playback) {
        mix_ = mix;
        record(*this);
        auto listening = route(monitor);
        if (monitor != AudioRoute::Mix && (!validVfo(int(monitor)) || !channels_[int(monitor)].present)) {
            silence_.assign(mix.size(), 0.f);
            listening = silence_;
        }
        network(listening);
        applyGain(listening, gain, pan);
        playback(Pcm(output_));
        const bool monitorChanged = monitor != previous_ || gain != gain_ || pan != pan_
            || (monitor == AudioRoute::Mix && changed);
        gain_ = gain;
        pan_ = pan;
        previous_ = monitor;
        for (auto& port : ports_)
            if (port.to) deliver(port, monitor, monitorChanged, overloaded);
    }

private:
    struct Channel {
        Pcm samples;
        bool present = false, raw = false, decoded = false, changed = false;
    };
    struct Port {
        audio::AudioStream* stream;
        audio::Subscription to{};
        audio::Boundary pending = audio::Boundary::Restart, unavailable = audio::Boundary::None;
        AudioTaps stages;
    };
    void applyGain(Pcm samples, float gain, float pan);
    void deliver(Port& port, AudioRoute monitor, bool changed, bool overloaded);
    std::array<Port,2> ports_;
    std::array<AudioTaps*,kMaxVfos> requested_{};
    AudioRoute previous_ = AudioRoute::Mix;
    float gain_ = 0, pan_ = 0;
    std::array<Channel, kMaxVfos> channels_{};
    Pcm mix_;
    // 20 ms source blocks normally produce <= 961 frames. Larger bursts
    // exceeding the staging limit invalidate analysis only, never playback.
    static constexpr std::size_t maxSamples = 4096*2;
    std::vector<float> stages_, silence_, left_, right_, output_;
    MonitorGain leftGain_, rightGain_;
};

} // namespace sdrx
