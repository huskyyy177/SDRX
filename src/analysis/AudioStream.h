#pragma once

#include "core/SpscRingBuffer.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <span>

namespace sdrx::audio {

// SDRX produces stereo PCM at the same clock for all four stages.
// The stream never owns a receiver, playback endpoint or GUI object.
enum class Tap : unsigned { Off, Demodulated, Filtered, Gain, Monitor };
struct Selection {
    Tap signal = Tap::Gain;
    Tap reference = Tap::Off;
    unsigned channel = 0;
    bool needs(Tap stage) const { return stage == signal || stage == reference; }
    bool operator==(const Selection&) const = default;
};

struct Subscription : Selection {
    std::uint64_t token = 0;
    explicit operator bool() const { return token != 0; }
};

enum class Boundary : unsigned {
    None, Restart, SourceGap, Route, Overflow, InvalidSample, Unavailable, Unaligned
};

struct Stereo {
    float left, right;
};
static_assert(sizeof(Stereo) == sizeof(float) * 2);

struct Packet {
    static constexpr std::size_t capacity = 256;
    std::uint64_t token = 0, first = 0;
    unsigned frames = 0;
    Boundary boundary = Boundary::None;
    int delay = 0; // Signal latency minus reference latency, in frames.
    bool overloaded = false;
    int monitorRoute = -2; // -2 unavailable, -1 mix, or the monitored channel ID
    std::array<Stereo, capacity> signal{}, reference{};
};

// One DSP producer, one consumer. A selection change is atomic including the
// generation, so even switching A -> B -> A cannot admit an old partial window.
class AudioStream {
public:
    explicit AudioStream(std::size_t packets = 128) : packets_(packets) {}
    Subscription subscribe(Selection selection);  // Control thread, consumer stopped
    void unsubscribe() noexcept;
    Subscription subscription() const noexcept;

    // DSP thread. No allocation, locks, wakeups or retries. Sizes count floats.
    void publish(Subscription to, std::span<const float> signal,
                 std::span<const float> reference = {}, int delay = 0,
                 Boundary boundary = Boundary::None, bool overloaded = false, int monitorRoute = -2) noexcept;
    void interrupt(Subscription to, Boundary reason) noexcept;
    std::uint64_t droppedFrames() const noexcept { return dropped_.load(std::memory_order_relaxed); }

    // Consumer only. A packet never contains samples from different epochs.
    bool read(Packet& packet) noexcept { return packets_.read(&packet, 1) == 1; }

private:
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    SpscRingBuffer<Packet> packets_;
    std::atomic<std::uint64_t> request_{0}, dropped_{0};
    std::uint64_t generation_ = 0; // Control only
    std::uint64_t writerToken_ = 0, cursor_ = 0; // Producer only
    Boundary pending_ = Boundary::None;
    void prepare(Subscription to) noexcept;
};

} // namespace sdrx::audio
