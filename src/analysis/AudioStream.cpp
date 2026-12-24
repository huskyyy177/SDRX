#include "analysis/AudioStream.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace sdrx::audio {

Subscription AudioStream::subscribe(Selection selection) {
    if (selection.signal == Tap::Off || selection.signal > Tap::Monitor ||
        selection.reference > Tap::Monitor || selection.signal == selection.reference || selection.channel > 255)
        throw std::invalid_argument("Invalid audio tap selection");
    // Discard only from the read head. The producer may still finish an old block.
    packets_.discard(packets_.readAvailable());
    const auto token = (++generation_ << 16) | (selection.channel << 8) |
        (unsigned(selection.reference) << 4) | unsigned(selection.signal);
    request_.store(token, std::memory_order_release);
    return {selection, token};
}

void AudioStream::unsubscribe() noexcept {
    request_.store(0, std::memory_order_release);
}

Subscription AudioStream::subscription() const noexcept {
    const auto token = request_.load(std::memory_order_acquire);
    return {{Tap(token & 15), Tap((token >> 4) & 15), unsigned((token >> 8) & 255)}, token};
}

void AudioStream::prepare(Subscription to) noexcept {
    if (writerToken_ == to.token) return;
    writerToken_ = to.token;
    cursor_ = 0;
    pending_ = Boundary::Restart;
}

void AudioStream::interrupt(Subscription to, Boundary reason) noexcept {
    if (!to) return;
    prepare(to);
    pending_ = reason;
    Packet message;
    message.token = to.token;
    message.first = cursor_;
    message.boundary = reason;
    if (packets_.write(&message, 1)) pending_ = Boundary::None;
}

void AudioStream::publish(Subscription to, std::span<const float> signal,
                          std::span<const float> reference, int delay, Boundary boundary, bool overloaded, int monitorRoute) noexcept {
    if (!to) return;
    prepare(to);
    const bool paired = to.reference != Tap::Off;
    if (signal.size() % 2 || (paired && signal.size() != reference.size()) ||
        delay < -4800 || delay > 4800) {
        interrupt(to, Boundary::Unaligned);
        return;
    }
    if (boundary != Boundary::None) pending_ = boundary;
    Packet packet;
    packet.token = to.token;
    packet.delay = paired ? delay : 0;
    packet.overloaded = overloaded;
    packet.monitorRoute = monitorRoute;
    while (!signal.empty()) {
        const auto frames = std::min(Packet::capacity, signal.size()/2);
        packet.first = cursor_;
        packet.frames = static_cast<unsigned>(frames);
        packet.boundary = pending_;
        std::memcpy(packet.signal.data(), signal.data(), frames * sizeof(Stereo));
        if (paired) std::memcpy(packet.reference.data(), reference.data(), frames * sizeof(Stereo));
        if (!packets_.write(&packet, 1)) {
            const auto lost = signal.size()/2;
            dropped_.fetch_add(lost, std::memory_order_relaxed);
            cursor_ += lost;
            pending_ = Boundary::Overflow;
            break;
        }
        pending_ = Boundary::None;
        cursor_ += frames;
        signal = signal.subspan(frames * 2);
        if (paired) reference = reference.subspan(frames * 2);
    }
}

} // namespace sdrx::audio
