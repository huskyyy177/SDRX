#pragma once
#include "core/Types.h"
#include "dsp/Resampler.h"
#include <array>
#include <functional>
#include <span>
#include <string>
namespace sdrx::radio {
class M17Modem {
public:
    static bool available();
    M17Modem(double inputRate,const std::string& source="NOCALL",const std::string& destination="ALL");
    ~M17Modem();
    void encode(const std::function<float()>& speech,std::vector<cf32>& iq24k);
    unsigned receive(std::span<const cf32> iq,std::vector<float>& speech48k,std::string& label);
private:
    void* codec_=nullptr; void* link_=nullptr;
    cf32 previous_{}; double rate_,fmPhase_=0; int frame_=-2;
    std::array<double,41> history_{};unsigned head_=0;
    double filter(double x);
    std::unique_ptr<RationalResampler> rateConv_,speechConv_;
    std::vector<float> disc_,audio_,matched_,decoded_,tmp_;
};
}
