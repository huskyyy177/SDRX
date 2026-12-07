#pragma once
#include "radio/Packet.h"

namespace sdrx::radio {
// One AIS application-specific binary broadcast, with a single-slot bit budget.
class AisBurst {
public:
    AisBurst(std::string_view mmsi, int dac, int function, std::string_view hex, double rate);
    cf32 next();
private:
    Bytes levels_;
    double clock_=0, phase_=0, step_;
    std::array<std::array<double,5>,128> shape_{};
};
}
