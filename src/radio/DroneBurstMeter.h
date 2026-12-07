#pragma once
#include "dsp/Fft.h"
#include "radio/Packet.h"
#include "dsp/Resampler.h"
#include <array>
#include <deque>
#include <span>

namespace sdrx::radio {
// Receive-only measurement of paired DroneID OFDM training symbols.
class DroneBurstMeter {
public:
    explicit DroneBurstMeter(double inputRate);
    unsigned feed(std::span<const cf32> iq, const Report& report = {});
    double confidence() const { return confidence_; }
private:
    static constexpr int symbol = 1024, window = 2048, separation = 2192;
    Fft fft_{window}, symbolFft_{symbol};
    std::array<cf32,601> channelReference_[2];
    std::deque<std::size_t> detected_;
    std::size_t base_ = 0;
    std::optional<Message> decodeAirframe(const cf32* firstPilot);
    std::array<std::array<cf32,window>,2> filters_{};
    std::array<cf32,window> spectrum_{}, correlation_{};
    std::array<float,symbol> firstScores_{};
    std::deque<float> firstHistory_;
    std::vector<cf32> pending_;
    RationalResampler resampleI_, resampleQ_;
    std::vector<float> inI_, inQ_, outI_, outQ_;
    std::size_t sample_ = 0, nextBurst_ = 0;
    double confidence_ = 0;
    unsigned measure(std::span<const cf32> block);
};
}
