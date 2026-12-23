#pragma once
#include "core/Types.h"
#include "dsp/Resampler.h"
#include <functional>
#include <span>

namespace sdrx::radio {
// Codec2's stable C ABI. Each channel owns a modem, including its clock recovery.
class FreeDv {
public:
    static bool available();
    FreeDv(int mode, double inputRate);
    ~FreeDv();
    FreeDv(const FreeDv&)=delete;
    void receive(std::span<const cf32> iq, std::vector<float>& speech48k);
    void encode(const std::function<float()>& speechSample, std::vector<cf32>& frame);
    bool locked() const;
    int modemRate() const { return modemRate_; }
    int speechRate() const { return speechRate_; }
private:
    void* modem_ = nullptr;
    int modemRate_,speechRate_,nominal_,speechCount_,maxModem_;
    std::unique_ptr<RationalResampler> iRate_,qRate_,audioRate_;
    std::vector<float> inI_,inQ_,downI_,downQ_,decoded_,resampled_;
    std::vector<cf32> pending_;
    std::vector<short> samples_;
};
}
