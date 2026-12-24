#pragma once

#include "analysis/AudioStream.h"
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

namespace sdrx {

// One contiguous 48 kHz stereo capture per run. It owns its own subscription
// and disk worker, independent of spectrum display, trigger and FFT settings.
class TapRecorder {
public:
    enum class State { Idle, Recording, Finishing, Done };
    struct Result {
        std::filesystem::path file;
        std::string error;
        audio::Boundary endedBy = audio::Boundary::None;
        std::uint64_t clipped = 0;
    };
    ~TapRecorder();
    std::shared_ptr<audio::AudioStream> stream() const { return stream_; }
    bool start(const std::filesystem::path& path, bool flac, audio::Selection selection);
    void stop();
    State state() const { return state_.load(std::memory_order_acquire); }
    std::uint64_t frames() const { return frames_.load(std::memory_order_relaxed); }
    Result take(); // Control thread, after Done

private:
    void write(std::stop_token stop, const std::filesystem::path& path, bool flac, audio::Subscription input);
    std::shared_ptr<audio::AudioStream> stream_ = std::make_shared<audio::AudioStream>(256);
    std::atomic<State> state_{State::Idle};
    std::atomic<std::uint64_t> frames_{0};
    Result result_;
    std::jthread thread_;
};

} // namespace sdrx
