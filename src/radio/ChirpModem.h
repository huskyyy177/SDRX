#pragma once
#include "radio/Packet.h"
#include "dsp/Fft.h"

namespace sdrx::radio {
// Explicit-header LoRa PHY: SF7, 125 kHz bandwidth, CRC and network sync 0x34.
Bytes chirpSymbols(std::span<const std::uint8_t> payload);
class ChirpWriter {
public:
    ChirpWriter(std::string_view payload,double rate);
    cf32 next();
private:
    Bytes symbols_;
    double chip_=0, step_;
};
class ChirpReader {
public:
    explicit ChirpReader(double rate);
    void feed(std::span<const cf32> iq,const Report& report);
private:
    struct Peak {int bin; double concentration;};
    Peak peak(size_t offset,bool down);
    size_t inspect(const Report& report);
    Fft fft_{128};
    std::array<cf32,128> reference_, work_;
    std::vector<cf32> buffer_;
    double stride_,nextSample_=0;
    cf32 previous_{};
    bool initialized_=false;
};
}
