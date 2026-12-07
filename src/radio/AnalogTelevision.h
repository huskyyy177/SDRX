#pragma once
#include "core/Types.h"
#include "radio/Packet.h"

namespace sdrx::radio {
// Negative-AM luminance, with half-line equalizing and broad sync pulses.
// The receiver publishes a field at a time so motion is not interlace-combed.
struct TelevisionFormat {
    bool pal;
    static constexpr int width=320;
    int height() const { return pal?288:240; }
    int halfLines() const { return pal?625:525; }
    int equalizers() const { return pal?5:6; }
    int activeStart() const { return pal?44:40; }
    double lineRate() const { return pal?15625.:15750000./1001.; }
};
class AtvWriter {
public:
    AtvWriter(bool pal,double rate,const Bytes& luminance);
    float next();
private:
    TelevisionFormat format_;
    double phase_=0, step_, lineSeconds_;
    int half_=0;
    Bytes picture_;
};
class AtvReader {
public:
    AtvReader(bool pal,double rate);
    using Picture=std::function<void(const Bytes&)>;
    void feed(std::span<const cf32> iq,const Picture& publish);
private:
    void pulse(std::int64_t start,int length,const Picture& publish);
    TelevisionFormat format_;
    double rate_, lineSamples_, peakFall_;
    float peak_=0;
    std::int64_t sample_=0, field_=-1, lastLine_=-1;
    int pulseSize_=0, broad_=0, receivedLines_=0;
    std::vector<float> delay_;
    Bytes fieldPixels_;
};
}
