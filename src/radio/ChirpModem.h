#pragma once
#include "radio/Packet.h"
#include "dsp/Fft.h"

namespace sdrx::radio {
// Explicit header, CRC, public sync word 0x34. Low-data-rate optimisation
// follows symbol duration. The first block always uses SF-2 and 4/8.
struct ChirpSettings {
    int sf=7,bandwidth=125000,cr=1;
    bool valid() const {
        return sf>=7 && sf<=12 && (bandwidth==125000 || bandwidth==250000 || bandwidth==500000) && cr>=1 && cr<=4;
    }
    int chips() const;
    int rows() const {return sf-((chips()*1000>=16*bandwidth)?2:0);}
};
Bytes chirpSymbols(std::span<const std::uint8_t> payload);
std::vector<std::uint16_t> chirpSymbols(std::span<const std::uint8_t> payload,ChirpSettings options);
class ChirpWriter {
public:
    ChirpWriter(std::string_view payload,double rate,ChirpSettings options={});
    cf32 next();
private:
    std::vector<std::uint16_t> symbols_;
    int chips;
    double chip_=0, step_;
};
class ChirpReader {
public:
    explicit ChirpReader(double rate,ChirpSettings options={});
    std::uint64_t rejected() const {return rejected_;}
    void feed(std::span<const cf32> iq,const Report& report);
private:
    struct Peak {int bin; double concentration;};
    Peak peak(size_t offset,bool down);
    size_t inspect(const Report& report);
    size_t inspectPhase(const Report& report);
    ChirpSettings options_;
    int chips;
    int wrapBin(int v) const {return (v%chips+chips)%chips;}
    int distance(int v) const {return wrapBin(v+chips/2)-chips/2;}
    Fft fft_;
    std::vector<cf32> reference_,work_;
    std::uint64_t rejected_=0;
    size_t needed_=0,phase_=0;
    std::vector<cf32> buffer_;
    double stride_,nextSample_=1;
    cf32 previous_{};
    bool initialized_=false;
};
}
