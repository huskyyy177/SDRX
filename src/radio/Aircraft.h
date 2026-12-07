#pragma once
#include "radio/Packet.h"
#include <map>

namespace sdrx::radio {
class AircraftReceiver {
public:
    void feed(std::span<const cf32> iq, double rate, const Report& report);
    std::optional<Message> decode(std::span<const std::uint8_t> frame, double seconds);
private:
    struct Position { double lat = 0, lon = 0, seconds = -100; };
    struct Airframe {
        std::array<Position,2> fixes;
        TrafficInfo traffic;
        double last = -1000, altitudeAt = -1000, motionAt = -1000;
    };
    std::map<unsigned, Airframe> planes_;
    std::vector<float> envelope_;
    std::uint64_t consumed_ = 0;
    double fraction_ = 0, energy_ = 0;
};
} // namespace sdrx::radio
