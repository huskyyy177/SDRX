#pragma once
#include "radio/Packet.h"
#include "dsp/Resampler.h"

namespace sdrx::radio {
class AcarsReceiver {
public:
    explicit AcarsReceiver(double rate);
    void feed(std::span<const cf32> iq, const Report& report);
private:
    struct Slicer {
        unsigned history=0, bitCount=0;
        bool collecting=false, invert=false;
        int crcBytes=-1;
        double angle=0, drift=0;
        Bytes bytes;
        std::optional<Message> bit(bool one);
    };
    RationalResampler to12k_;
    std::array<Slicer,5> slices_;
    std::array<std::complex<double>,10> taps_{};
    std::array<double,10> window_{};
    std::vector<float> envelope_, audio_;
    std::complex<double> oscillator_{1.,0.};
    std::uint64_t position_=0, reportedAt_=0;
    double dc_=0;
};
}
