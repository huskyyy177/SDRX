#pragma once
#include "radio/Packet.h"

namespace sdrx::radio {
class Psk31Receiver {
public:
    explicit Psk31Receiver(double rate);
    void feed(std::span<const cf32> iq, const Report& report);
private:
    void bit(bool value, const Report& report);
    double sampleStep_, samplePhase_=0, frequency_=0;
    std::complex<double> sum_{}, previous_{};
    std::array<double,16> magnitudes_{};
    int bucket_=0, best_=0, sinceDecision_=32;
    unsigned word_=0, length_=0, zeros_=2;
};
class IlsReceiver {
public:
    explicit IlsReceiver(double rate);
    void feed(std::span<const cf32> iq, const Report& report);
private:
    const double rate_;
    std::array<std::complex<double>,2> oscillator_{{1.,1.}}, rotation_, tone_{};
    double carrier_=0; unsigned count_=0;
};
// A chart scans at constant speed. Black and white are -400 and +400 Hz
// from the RF centre. IOC 576 at 120 lines/minute is the HF marine profile.
class WeatherFax {
public:
    static constexpr int width=1810;
    explicit WeatherFax(double rate);
    void feed(std::span<const cf32> iq, const std::function<void(Bytes)>& row);
private:
    double rate_, pixelStep_, phase_=0, sum_=0;
    std::size_t count_=0, column_=0;
    cf32 previous_{};
    Bytes pixels_;
    int whiteStart_=-1;
};
}
