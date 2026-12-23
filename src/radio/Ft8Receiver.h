#pragma once

#include "dsp/Fft.h"
#include "dsp/Resampler.h"
#include "radio/Packet.h"
#include <array>
#include <deque>
#include <future>

namespace sdrx::radio {
// Analyze the USB side of the dial frequency. The sliding window uses sample
// time, so recordings need neither a UTC timestamp nor a slot-aligned start.
class Ft8Receiver {
public:
    explicit Ft8Receiver(double inputRate);
    void finish(const Report& report);
    void feed(std::span<const cf32> iq, const Report& report);
private:
    struct Reception { std::string text; int bin; std::int64_t hopIndex; };
    static std::vector<Reception> decode(Bytes magnitudes, std::int64_t first);
    void transform();
    void launch();
    void collect(const Report& report);
    static constexpr int fftLength=4096, hop=1024, bins=448, lowBin=16;
    static constexpr int symbols=90, stride=2*2*bins;
    RationalResampler real_, imag_;
    std::vector<float> scratch_, i_, q_;
    Fft fft_{fftLength};
    std::array<cf32,fftLength> delay_{}, spectrum_{};
    std::array<float,fftLength> window_{};
    Bytes history_ = Bytes(symbols * stride);
    int cursor_=0;
    std::int64_t hops_=0,lastJob_=0;
    std::future<std::vector<Reception>> job_;
    std::deque<Reception> recent_;
};
} // namespace sdrx::radio
