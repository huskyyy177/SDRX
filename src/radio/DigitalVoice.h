#pragma once
#include "dsp/Resampler.h"
#include "core/Types.h"
#include <span>
#include <string>
namespace sdrx::radio {
class DigitalVoice {
public:
    static bool available();
    DigitalVoice(int mode,double rate);
    ~DigitalVoice();
    void feed(std::span<const cf32> iq,std::vector<float>& speech,std::string& label);
private:
    void* state_{};
    double rate_; cf32 previous_{};
    RationalResampler rateConverter_,voiceConverter_{8000,48000};
    std::vector<float> fm_,base_,mono_,resampled_;
};
}
