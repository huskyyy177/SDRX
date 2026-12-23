#pragma once
#include "core/SampleEvents.h"
#include "dsp/Demodulator.h"
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace sdrx {
// Independent detector and audio sinks, allocated only while armed.
class BurstCapture {
public:
    using Clock=std::chrono::steady_clock;
    using Now=std::function<Clock::time_point()>;
    struct Status {
        std::vector<double> active;
        std::uint64_t input=0, dropped=0, lastTrigger=0, lastFirst=0;
        int count=0;
        std::string error;
        std::filesystem::path file;
    };
    BurstCapture(const std::filesystem::path& directory,const DemodParams& params,double rate,double center,
                 int margin,int limit,Now now=[] { return Clock::now(); });
    ~BurstCapture();
    void push(std::span<const cf32> samples,double rate,const RfBlockState& state);
    Status status() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace sdrx
