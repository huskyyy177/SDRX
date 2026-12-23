#include "radio/FreeDv.h"
#include "radio/CodecLibrary.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
namespace {
struct Api {
#ifdef _WIN32
    CodecLibrary library{"libcodec2"};
#else
    CodecLibrary library{"codec2"};
#endif
    void* (*open)(int){};
    void (*close)(void*){};
    int (*nin)(void*){},(*speechRate)(void*){},(*modemRate)(void*){},(*nominal)(void*){},(*speechSize)(void*){},(*maxSpeech)(void*){},(*maxModem)(void*){},(*sync)(void*){};
    int (*rx)(void*,short*,cf32*){};
    void (*tx)(void*,cf32*,short*){};
    void (*squelch)(void*,bool){};
    bool ready=false;
    Api() {
        ready=library.symbol(open,"freedv_open") && library.symbol(close,"freedv_close") && library.symbol(nin,"freedv_nin") && library.symbol(speechRate,"freedv_get_speech_sample_rate") && library.symbol(modemRate,"freedv_get_modem_sample_rate") && library.symbol(nominal,"freedv_get_n_nom_modem_samples") && library.symbol(speechSize,"freedv_get_n_speech_samples") && library.symbol(maxSpeech,"freedv_get_n_max_speech_samples") && library.symbol(maxModem,"freedv_get_n_max_modem_samples") && library.symbol(sync,"freedv_get_sync") && library.symbol(tx,"freedv_comptx") && library.symbol(rx,"freedv_comprx") && library.symbol(squelch,"freedv_set_squelch_en");
    }
};
Api& api() {static Api table; return table;}
}
bool FreeDv::available(){return api().ready;}
FreeDv::FreeDv(int mode,double inputRate) {
    auto& a=api(); if (!a.ready || !(modem_=a.open(mode))) throw std::runtime_error("FreeDV 编解码器不可用");
    try {
        modemRate_=a.modemRate(modem_); speechRate_=a.speechRate(modem_); nominal_=a.nominal(modem_); speechCount_=a.speechSize(modem_);
        const auto maxSpeech=a.maxSpeech(modem_);
        maxModem_=a.maxModem(modem_);
        if (modemRate_<8000 || modemRate_>192000 || speechRate_<8000 || speechRate_>192000 ||
            nominal_<1 || nominal_>maxModem_ || maxModem_>65536 || speechCount_<1 ||
            speechCount_>maxSpeech || maxSpeech>65536)
            throw std::runtime_error("FreeDV 采样率或缓冲长度不兼容");
        samples_.resize(maxSpeech); a.squelch(modem_,true);
        if (inputRate>0) { iRate_=std::make_unique<RationalResampler>(inputRate,modemRate_); qRate_=std::make_unique<RationalResampler>(inputRate,modemRate_); audioRate_=std::make_unique<RationalResampler>(speechRate_,48000); }
    } catch (...) {a.close(modem_); throw;}
}
FreeDv::~FreeDv(){api().close(modem_);}
bool FreeDv::locked() const{return api().sync(modem_)!=0;}
void FreeDv::encode(const std::function<float()>& speechSample,std::vector<cf32>& frame) {
    for(int i=0;i<speechCount_;++i) samples_[i]=short(std::clamp(speechSample(),-1.f,1.f)*30000);
    frame.resize(nominal_); api().tx(modem_,frame.data(),samples_.data()); for(auto& s:frame)s/=32768.f;
}
void FreeDv::receive(std::span<const cf32> iq,std::vector<float>& result) {
    inI_.resize(iq.size()); inQ_.resize(iq.size());
    for(std::size_t i=0;i<iq.size();++i) {inI_[i]=iq[i].real(); inQ_[i]=iq[i].imag();}
    iRate_->process(inI_.data(),inI_.size(),downI_); qRate_->process(inQ_.data(),inQ_.size(),downQ_);
    for(std::size_t i=0;i<downI_.size();++i) pending_.emplace_back(downI_[i]*32768,downQ_[i]*32768);
    result.clear(); std::size_t used=0;
    while(true) {
        int n=api().nin(modem_);
        if (n<1 || n>maxModem_) throw std::runtime_error("FreeDV 请求的输入帧长度无效");
        if (pending_.size()-used<std::size_t(n)) break;
        int ns=api().rx(modem_,samples_.data(),pending_.data()+used); used+=n;
        decoded_.resize(checkedOutput(ns,samples_.size())); for(int i=0;i<ns;++i) decoded_[i]=samples_[i]/32768.f;
        if(ns>0) {audioRate_->process(decoded_.data(),decoded_.size(),resampled_); result.insert(result.end(),resampled_.begin(),resampled_.end());}
    }
    pending_.erase(pending_.begin(),pending_.begin()+used);
}
}
