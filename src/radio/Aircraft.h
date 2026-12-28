#pragma once
#include "radio/Packet.h"
#include <map>

namespace sdrx::radio {
class AircraftReceiver {
public:
    explicit AircraftReceiver(std::optional<std::pair<double,double>> reference={}) : reference_(reference) {}
    std::uint64_t rejected() const {return rejected_;}
    std::uint64_t pulseTrains() const {return pulseTrains_;}
    void feed(std::span<const cf32> iq, double rate, const Report& report);
    std::optional<Message> decode(std::span<const std::uint8_t> frame, double seconds);
private:
    struct Position { double lat = 0, lon = 0, seconds = -100; };
    struct Airframe {
        std::array<Position,2> fixes,surface;
        TrafficInfo traffic;
        double last = -1000, altitudeAt = -1000, motionAt = -1000;
    };
    std::map<unsigned, Airframe> planes_;
    std::vector<float> envelope_;
    std::optional<std::pair<double,double>> reference_;
    std::uint64_t consumed_ = 0,rejected_=0,pulseTrains_=0;
    double fraction_ = 0, energy_ = 0;
};
} // namespace sdrx::radio
