#pragma once
#include "core/Types.h"
#include "radio/Dsc.h"
#include "radio/Navtex.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace sdrx::radio {
using Bytes = std::vector<std::uint8_t>;
struct TrafficInfo {
    std::string call;
    std::optional<unsigned> shipType;
    std::optional<double> altitudeFt, speedKt, course, climbFpm;
};
struct AprsTelemetry {
    std::string sequence;
    std::array<unsigned,5> analog{};
    std::string digital;
};
struct Message {
    std::string text, station;
    std::optional<double> latitude, longitude;
    std::optional<double> radial; // VOR magnetic radial from the transmitting beacon.
    TrafficInfo traffic;
    std::optional<std::int64_t> receptionMs; // from start of the contiguous decoder stream
    std::optional<int> audioOffsetHz; // FT8 offset from the dial frequency.
    std::vector<std::uint8_t> raw;
    std::optional<AprsTelemetry> telemetry;
};
using Report = std::function<void(Message)>;

std::uint16_t frameCrc(std::span<const std::uint8_t> bytes);
Bytes rttySymbols(std::string_view text);
Bytes packetSymbols(std::string_view source, std::string_view destination, std::string_view text);
void readAprsPosition(Message& result, std::string_view payload);
std::optional<Message> readPacket(std::span<const std::uint8_t> frame);
std::optional<Message> readAis(std::span<const std::uint8_t> frame);

// The deframer consumes decoded NRZ bits and emits octets only after the FCS checks.
class Hdlc {
public:
    void bit(bool value, const std::function<void(std::span<const std::uint8_t>)>& receive);
private:
    Bytes bits_;
    unsigned window_ = 0;
    bool collecting_ = false;
};

enum class FskMode { Rtty, Packet, Ais, DscHf, DscVhf, Navtex };
class FskReceiver {
public:
    FskReceiver(FskMode mode, double rate, double baud = 45.45, double shift = 170, bool reverse = false);
    void feed(std::span<const cf32> iq, const Report& report);
private:
    void serial(bool mark, const Report& report);
    double toneDifference(double audio);
    FskMode mode_;
    double rate_, baud_, shift_, phase_ = 0, lowpass_ = 0, alpha_;
    bool reverse_, level_ = true, previousLevel_ = true, sampled_ = true, figures_ = false;
    int serialBit_ = -2, code_ = 0;
    cf32 previous_{};
    struct Correlator {
        std::complex<double> oscillator{1,0}, rotation, sum{};
        std::vector<std::complex<double>> history;
    } tones_[2];
    std::size_t cursor_ = 0;
    Hdlc hdlc_;
    DscFramer dsc_;
    NavtexFramer navtex_;
};
unsigned field(std::span<const std::uint8_t> bytes, unsigned first, unsigned count);
} // namespace sdrx::radio
