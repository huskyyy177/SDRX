#include "radio/DigitalVoice.h"
#include "radio/CodecLibrary.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
namespace sdrx::radio {
namespace {
struct Api {
    CodecLibrary library{"sdrx_dvoice"};
    void* (*open)(int){};
    void (*close)(void*){};
    int (*decode)(void*,const short*,int,short*,int,char*,int){};
    bool ready=library.symbol(open,"sdrx_voice_open") && library.symbol(close,"sdrx_voice_close") && library.symbol(decode,"sdrx_voice_decode");
};
Api& api(){static Api functions;return functions;}
}
bool DigitalVoice::available(){return api().ready;}
DigitalVoice::DigitalVoice(int mode,double rate):rate_(rate),rateConverter_(rate,48000){
    if(!available() || !(state_=api().open(mode)))throw std::runtime_error("数字语音解码器不可用");
}
DigitalVoice::~DigitalVoice(){api().close(state_);}
void DigitalVoice::feed(std::span<const cf32> iq,std::vector<float>& speech,std::string& label){
    fm_.resize(iq.size());double scale=rate_/(kTwoPi*2400.);
    for(std::size_t i=0;i<iq.size();++i){fm_[i]=float(std::arg(iq[i]*std::conj(previous_))*scale);previous_=iq[i];}
    rateConverter_.process(fm_.data(),fm_.size(),base_);speech.clear();
    std::array<short,480> input;std::array<short,4096> decodedSlots;
    for(std::size_t first=0;first<base_.size();first+=input.size()) {
        auto n=std::min(input.size(),base_.size()-first);
        for(std::size_t i=0;i<n;++i)input[i]=short(std::clamp(base_[first+i]*10000.f,-32767.f,32767.f));
        char status[80]{};int frames=api().decode(state_,input.data(),int(n),decodedSlots.data(),int(decodedSlots.size()/2),status,sizeof(status));
        status[sizeof(status)-1]=0;
        label=status;
        mono_.resize(checkedOutput(frames,decodedSlots.size()/2));for(int i=0;i<frames;++i){int a=decodedSlots[2*i],b=decodedSlots[2*i+1];mono_[i]=float(a+b)/((a && b)?65536.f:32768.f);}
        voiceConverter_.process(mono_.data(),mono_.size(),resampled_);speech.insert(speech.end(),resampled_.begin(),resampled_.end());
    }
}
}
