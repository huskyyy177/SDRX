#include "radio/BroadcastReceiver.h"
#include "radio/ReceiverBuffers.h"
#include "radio/CodecLibrary.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace sdrx::radio {
namespace {
struct Backend {
    CodecLibrary library;
    void* (*open)(const char*){};
    void (*close)(void*){};
    int (*push)(void*,const float*,int){};
    int (*read)(void*,int16_t*,int,int*,char*,int){};
    void* (*txOpen)(const char*,double,const char*){};
    void (*txClose)(void*){};
    int (*txFrame)(void*,float*,int){};
    bool ready=false,canTransmit=false;
    explicit Backend(const QByteArray& prefix):library(QString::fromLatin1(prefix)) {
        ready=library.symbol(open,prefix+"_open") && library.symbol(close,prefix+"_close") &&
              library.symbol(push,prefix+"_push") && library.symbol(read,prefix+"_read");
        if (prefix=="sdrx_drm") canTransmit=library.symbol(txOpen,prefix+"_tx_open") &&
              library.symbol(txClose,prefix+"_tx_close") && library.symbol(txFrame,prefix+"_tx_frame");
    }
};
Backend& backend(Broadcast type) {
    if (type==Broadcast::Dab) { static Backend dab("sdrx_dab"); return dab; }
    static Backend drm("sdrx_drm"); return drm;
}
int iqRate(Broadcast type) {return type==Broadcast::Dab?2048000:48000;}
}
bool BroadcastReceiver::available(Broadcast type){return backend(type).ready;}
BroadcastReceiver::BroadcastReceiver(Broadcast type,double rate,const std::string& service)
    : type_(type),inputI_(rate,iqRate(type)),inputQ_(rate,iqRate(type)) {
    if (!available(type) || !(state_=backend(type).open(service.c_str()))) throw std::runtime_error("广播接收器初始化失败");
}
BroadcastReceiver::~BroadcastReceiver(){if (state_) backend(type_).close(state_);}
void BroadcastReceiver::feed(std::span<const cf32> iq,std::string& status) {
    const float* input=reinterpret_cast<const float*>(iq.data());
    int count=int(iq.size());
    if (!inputI_.bypass()) {
        i_.resize(iq.size());q_.resize(iq.size());
        for (size_t n=0;n<iq.size();++n){i_[n]=iq[n].real();q_[n]=iq[n].imag();}
        inputI_.process(i_.data(),iq.size(),left_);inputQ_.process(q_.data(),iq.size(),right_);
        baseband_.resize(2*left_.size());
        for(size_t n=0;n<left_.size();++n){baseband_[2*n]=left_[n];baseband_[2*n+1]=right_[n];}
        count=int(left_.size());input=baseband_.data();
    }
    if (count<0 || count>1048576) throw std::runtime_error("广播解码器输入过长");
    const auto accepted=count ? checkedOutput(backend(type_).push(state_,input,count),count) : 0;
    const bool overrun=accepted!=std::size_t(count);
    int rate=48000; std::array<int16_t,8192> audio; char text[512]{};
    const int samples=backend(type_).read(state_,audio.data(),int(audio.size()),&rate,text,sizeof(text));
    text[sizeof(text)-1]=0;
    checkedOutput(samples,audio.size(),2);
    if (samples && (rate<8000 || rate>192000)) throw std::runtime_error("广播解码器输出采样率无效");
    const int n=samples/2;
    status=text; if(overrun) status+=" · I/Q 缓冲已满";
    if (!n) return;
    if (!audioL_ || audioL_->inputRate()!=rate) {
        audioL_=std::make_unique<RationalResampler>(rate,48000);audioR_=std::make_unique<RationalResampler>(rate,48000);pending_.clear();
    }
    i_.resize(n);q_.resize(n);
    for(int k=0;k<n;++k){i_[k]=audio[2*k]/32768.f;q_[k]=audio[2*k+1]/32768.f;}
    audioL_->process(i_.data(),n,left_);audioR_->process(q_.data(),n,right_);
    baseband_.resize(2*left_.size());
    for(size_t k=0;k<left_.size();++k){baseband_[2*k]=left_[k];baseband_[2*k+1]=right_[k];}
    dropped_+=appendSpeech(pending_,baseband_,2);
    frames_+=left_.size();
}
void BroadcastReceiver::render(std::vector<float>& stereo) {
    for (float& v:stereo) { if(pending_.empty()) v=0; else {v=pending_.front();pending_.pop_front();} }
}

bool DrmWriter::available() {return backend(Broadcast::Drm).canTransmit;}
DrmWriter::DrmWriter(const std::filesystem::path& file,double tone,const std::string& text,int rate)
    : real_(48000,rate),imag_(48000,rate) {
    const auto path=file.u8string();
    if (!available() || !(state_=backend(Broadcast::Drm).txOpen(reinterpret_cast<const char*>(path.c_str()),tone,text.c_str())))
        throw std::runtime_error("无法启动 DRM30 发射编码器，请检查音频文件与运行库");
}
DrmWriter::~DrmWriter(){if (state_) backend(Broadcast::Drm).txClose(state_);}
cf32 DrmWriter::next() {
    if (cursor_==i_.size()) {
        const int n=backend(Broadcast::Drm).txFrame(state_,reinterpret_cast<float*>(input_.data()),int(input_.size()*2));
        if (n<=0 || size_t(n)>input_.size()) throw std::runtime_error("DRM 发射帧编码失败");
        scratch_.resize(n);
        for (int k=0;k<n;++k) scratch_[k]=input_[k].real();
        real_.process(scratch_.data(),n,i_);
        for (int k=0;k<n;++k) scratch_[k]=input_[k].imag();
        imag_.process(scratch_.data(),n,q_);
        cursor_=0;
    }
    const size_t k=cursor_++;
    return {i_[k],q_[k]};
}
}
