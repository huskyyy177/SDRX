#pragma once
#include "core/Types.h"
#include "dsp/Resampler.h"
#include <array>
#include <cstdint>
#include <functional>
#include <span>

namespace sdrx::radio {
class AngelVoice {
public:
    static bool available();
    explicit AngelVoice(bool transmit, double rate);
    ~AngelVoice();
    void encode(const std::function<float()>& source, std::vector<cf32>& iq);
    unsigned receive(std::span<const cf32> iq, std::vector<float>& speech);
private:
    cf32 pulse(cf32 input);
    bool decode(std::span<const cf32> base, double slope, std::vector<float>& speech);
    bool transmit_;
    void* opus_=nullptr;
    RationalResampler real_,imag_;
    std::array<cf32,121> history_{};
    std::size_t head_=0;
    unsigned counter_=0;
    std::vector<float> inI_, inQ_, outI_, outQ_;
    std::vector<cf32> matched_;
};
}
