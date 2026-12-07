#pragma once
#include "radio/Packet.h"
#include <deque>

namespace sdrx::radio {
enum class ClockStation { Dcf77, Tdf, Wwvb, Jjy, Msf };
class RadioClock {
public:
    RadioClock(ClockStation station, double rate) : station_(station), rate_(rate) {}
    void feed(std::span<const cf32> iq, const Report& report);
private:
    static constexpr int ticksPerSecond = 200;
    void tick(double signal, const Report& report);
    void pushSymbol(int symbol, const Report& report);
    std::optional<Message> decode() const;
    ClockStation station_;
    double rate_, phase_=0, sum_=0, high_=0, low_=0, carrier_=0;
    cf32 previous_{};
    int count_=0, elapsed_=10000;
    bool active_=false, initialized_=false;
    std::array<int, ticksPerSecond> slot_{};
    std::deque<int> symbols_;
};
}
