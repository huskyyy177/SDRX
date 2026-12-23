#pragma once
#include "core/Types.h"
#include "dsp/Resampler.h"
#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>

namespace sdrx::radio {
class DvbTransport {
public:
    static bool available(bool transmit,bool s2=false);
    DvbTransport(double rate,int symbols,const std::filesystem::path& output,bool s2=false,std::filesystem::path program={});
    ~DvbTransport();
    struct State { std::uint64_t packets=0,dropped=0; std::string status; };
    State finish(std::stop_token stop={});
    State feed(std::span<const cf32> iq);
private:
    struct Worker;
    std::unique_ptr<Worker> worker_;
};
class DvbModulator {
public:
    DvbModulator(const std::filesystem::path& ts,int symbols,double rate,bool s2=false);
    ~DvbModulator();
    cf32 next();
private:
    struct Source;
    std::unique_ptr<Source> source_;
    RationalResampler real_,imag_;
    std::vector<float> scratch_,i_,q_;
    size_t cursor_=0;
};
}
