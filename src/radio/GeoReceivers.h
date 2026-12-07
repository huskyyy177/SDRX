#pragma once
#include "radio/Packet.h"

namespace sdrx::radio {
// Standard RS41-SG / SGP frames: whitened 4800 Bd FSK, CRC-checked status and GPS3.
class SondeReceiver {
public:
    explicit SondeReceiver(double rate) : step_(4800/rate) {}
    void feed(std::span<const cf32> samples, const Report& report);
private:
    void bit(bool mark, const Report& report);
    double step_, phase_ = 0, filtered_ = 0;
    cf32 previous_{};
    bool previousSign_ = false, inverted_ = false;
    std::uint64_t window_ = 0;
    std::array<std::uint8_t,320> bytes_{};
    unsigned index_ = 0, bitIndex_ = 0;
};
std::optional<Message> readSonde(std::span<const std::uint8_t> frame);

class VorReceiver {
public:
    explicit VorReceiver(double rate);
    void feed(std::span<const cf32> samples, const Report& report);
private:
    const double rate_, alpha_;
    const std::complex<double> subStep_, toneStep_;
    std::complex<double> sub_{1,0}, tone_{1,0}, previous_{}, variable_{}, reference_{};
    std::array<std::complex<double>,4> filters_{};
    std::array<double,4> envelope_{};
    int count_ = 0;
    double signal_ = 0;
};
}
