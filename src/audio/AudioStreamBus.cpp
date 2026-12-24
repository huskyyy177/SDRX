#include "audio/AudioStreamBus.h"
#include "dsp/StreamKernels.h"
#include <algorithm>
#include <utility>

namespace sdrx {
using audio::Boundary;
using audio::Tap;

AudioStreamBus::AudioStreamBus(audio::AudioStream* analysis, audio::AudioStream* capture)
    : ports_{Port{analysis}, Port{capture}}, stages_((bool(analysis)+bool(capture))*3*maxSamples) {
    silence_.reserve(maxSamples);
    left_.reserve(maxSamples/2);
    right_.reserve(maxSamples/2);
    output_.reserve(maxSamples);
}

void AudioStreamBus::begin(bool discontinuity) {
    channels_ = {};
    requested_ = {};
    if (discontinuity) {
        leftGain_ = MonitorGain{};
        rightGain_ = MonitorGain{};
    }
    auto buffer = std::span(stages_);
    for (auto& port : ports_) {
        if (!port.stream) continue;
        const auto to = port.stream->subscription();
        if (discontinuity) port.pending = Boundary::SourceGap;
        if (to.token != port.to.token) {
            port.pending = Boundary::Restart;
            port.unavailable = Boundary::None;
        }
        port.to = to;
        if (!to || to.channel >= requested_.size() ||
            (to.signal == Tap::Monitor && to.reference == Tap::Off)) continue;
        // A shared VFO is demodulated only once. The two subscriptions can
        // otherwise select completely different VFOs and stages.
        auto*& taps = requested_[to.channel];
        if (!taps) {
            port.stages = {};
            taps = &port.stages;
        }
        if (to.needs(Tap::Demodulated)) taps->demodulated = buffer.first(maxSamples);
        if (to.needs(Tap::Filtered)) taps->filtered = buffer.subspan(maxSamples, maxSamples);
        if (to.needs(Tap::Gain)) taps->gain = buffer.subspan(2*maxSamples, maxSamples);
        buffer = buffer.subspan(3*maxSamples);
    }
}

AudioTaps* AudioStreamBus::tapsFor(int id) {
    return validVfo(id) ? requested_[id] : nullptr;
}

void AudioStreamBus::channel(int id, Pcm samples, bool raw, bool decoded, bool changed) {
    channels_[id] = {samples, true, raw, decoded, changed};
}

AudioStreamBus::Pcm AudioStreamBus::route(AudioRoute source) const {
    if (source == AudioRoute::Mix) return mix_;
    return validVfo(int(source)) ? channels_[int(source)].samples : Pcm{};
}

void AudioStreamBus::applyGain(Pcm samples, float gain, float pan) {
    leftGain_.setTarget(gain * (1.f - std::max(0.f, pan)));
    rightGain_.setTarget(gain * (1.f + std::min(0.f, pan)));
    const auto frames = samples.size()/2;
    left_.resize(frames);
    right_.resize(frames);
    output_.resize(samples.size());
    const auto& kernels = detail::streamKernels();
    kernels.split(samples.data(), left_.data(), right_.data(), frames);
    leftGain_.process(left_.data(), frames);
    rightGain_.process(right_.data(), frames);
    kernels.pack(left_.data(), right_.data(), output_.data(), frames);
}

void AudioStreamBus::deliver(Port& port, AudioRoute monitor, bool changed, bool overloaded) {
    const auto& to = port.to;
    const auto* requested = to.channel < requested_.size() ? requested_[to.channel] : nullptr;
    const AudioTaps empty{};
    const AudioTaps& taps = requested ? *requested : empty;
    const auto unavailable = [&](Boundary reason) {
        if (port.unavailable != reason) port.stream->interrupt(to, reason);
        port.unavailable = reason;
    };
    const bool paired = to.reference != Tap::Off;
    const bool output = to.needs(Tap::Monitor);
    const bool needsVfo = paired || !output;
    if (needsVfo && (!requested || !channels_[to.channel].present || !taps.valid))
        return unavailable(Boundary::Unavailable);
    bool newConditions = needsVfo && channels_[to.channel].changed;
    if (output) {
        const bool mix = monitor == AudioRoute::Mix;
        if (mix ? std::any_of(channels_.begin(), channels_.end(), [](const auto& c) { return c.raw; })
                : !validVfo(int(monitor)) || !channels_[int(monitor)].present || channels_[int(monitor)].raw)
            return unavailable(Boundary::Unavailable);
        newConditions |= changed || (mix
            ? std::any_of(channels_.begin(), channels_.end(), [](const auto& c) { return c.changed; })
            : channels_[int(monitor)].changed);
        if (paired) {
            // A mixed bus with more than one source is not a transfer pair.
            const auto active = std::count_if(channels_.begin(), channels_.end(), [](const auto& c) { return c.present; });
            if ((mix ? active != 1 : int(monitor) != int(to.channel)) ||
                channels_[to.channel].decoded || output_.size() != taps.samples)
                return unavailable(Boundary::Unaligned);
        }
    }
    if (paired && taps.transitioning && to.needs(Tap::Demodulated))
        return unavailable(Boundary::Unaligned);
    if ((newConditions || port.unavailable != Boundary::None) &&
        port.pending == Boundary::None) port.pending = Boundary::Route;
    port.unavailable = Boundary::None;
    const auto data = [&](Tap tap) -> Pcm {
        switch (tap) {
        case Tap::Demodulated: return taps.demodulated.first(taps.samples);
        case Tap::Filtered: return taps.filtered.first(taps.samples);
        case Tap::Gain: return taps.gain.first(taps.samples);
        case Tap::Monitor: return output_;
        default: return {};
        }
    };
    const auto latency = [&](Tap tap) { return tap == Tap::Demodulated ? 0 : taps.latency; };
    const auto signal = data(to.signal);
    if (signal.empty()) return;
    port.stream->publish(to, signal, data(to.reference), latency(to.signal)-latency(to.reference),
                         std::exchange(port.pending, Boundary::None), overloaded, output ? int(monitor) : -2);
}

} // namespace sdrx
