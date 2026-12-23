#include "radio/Ft8Receiver.h"
#include <decode.h>
#include <algorithm>
#include <chrono>
#include <cmath>

namespace sdrx::radio {
Ft8Receiver::Ft8Receiver(double inputRate) : real_(inputRate,12800), imag_(inputRate,12800) {
    for (int k=0; k<fftLength; ++k)
        window_[k]=float((1-std::cos(kTwoPi*k/fftLength))/fftLength);
}

std::vector<Ft8Receiver::Reception> Ft8Receiver::decode(Bytes mag, std::int64_t first) {
    ftx_waterfall_t wf{symbols,symbols,bins,2,2,mag.data(),stride,FTX_PROTOCOL_FT8};
    std::array<ftx_candidate_t,140> candidates;
    const int count=ftx_find_candidates(&wf,int(candidates.size()),candidates.data(),10);
    std::vector<Reception> result;
    for (int k=0; k<count; ++k) {
        const auto& candidate=candidates[k];
        ftx_message_t message{};
        ftx_decode_status_t status{};
        if (!ftx_decode_candidate(&wf,&candidate,25,&message,&status)) continue;
        char text[FTX_MAX_MESSAGE_LENGTH]{};
        ftx_message_offsets_t fields{};
        if (ftx_message_decode(&message,nullptr,text,&fields)!=FTX_MESSAGE_RC_OK || !*text) continue;
        result.push_back({text,2*(lowBin+candidate.freq_offset)+candidate.freq_sub,first+2*candidate.time_offset+candidate.time_sub});
    }
    return result;
}

void Ft8Receiver::transform() {
    for (int k=0; k<fftLength; ++k) spectrum_[k]=delay_[(cursor_+k)%fftLength]*window_[k];
    fft_.forward(spectrum_.data());
    auto at=(hops_%(symbols*2))*2*bins;
    for (int half=0; half<2; ++half) {
        for (int k=0; k<bins; ++k) {
            const float power=std::norm(spectrum_[2*(k+lowBin)+half]);
            history_[at++]=std::uint8_t(std::clamp(240.f+20.f*std::log10(std::max(power,1e-12f)),0.f,255.f));
        }
    }
    ++hops_;
    if (hops_<2*symbols || (hops_-2*symbols)%24 || job_.valid()) return;
    launch();
}
void Ft8Receiver::launch() {
    lastJob_=hops_;
    const auto begin=history_.begin()+(hops_%(symbols*2))*2*bins;
    Bytes capture;
    capture.reserve(history_.size());
    capture.insert(capture.end(),begin,history_.end());
    capture.insert(capture.end(),history_.begin(),begin);
    job_=std::async(std::launch::async,decode,std::move(capture),hops_-2*symbols);
}

void Ft8Receiver::collect(const Report& report) {
    if (!job_.valid() || job_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    std::erase_if(recent_,[this](const auto& r){return hops_-r.hopIndex>2*(symbols+20);});
    for (auto& r:job_.get()) {
        const bool duplicate=std::any_of(recent_.begin(),recent_.end(),[&](const auto& prev){
            return prev.text==r.text && std::abs(prev.bin-r.bin)<=2 && std::abs(prev.hopIndex-r.hopIndex)<=8;
        });
        if (!duplicate) {
            const int hz=int(std::lround(r.bin*3.125));
            Message msg{std::to_string(hz)+" Hz  "+r.text}; msg.audioOffsetHz=hz;
            // 80 ms hops. The first window centre is 80 ms before sample zero.
            msg.receptionMs=std::max<std::int64_t>(0,(r.hopIndex-1)*80);
            report(std::move(msg));
            recent_.push_back(std::move(r));
        }
    }
}

void Ft8Receiver::finish(const Report& report) {
    if (job_.valid()) { job_.wait(); collect(report); }
    // A full FT8 transmission is 79 symbols. The ring is initially zero padded.
    if (hops_>=2*79 && hops_!=lastJob_) {
        launch();job_.wait();collect(report);
    }
}

void Ft8Receiver::feed(std::span<const cf32> iq, const Report& report) {
    collect(report);
    scratch_.resize(iq.size());
    std::transform(iq.begin(),iq.end(),scratch_.begin(),[](cf32 s){return s.real();});
    real_.process(scratch_.data(),iq.size(),i_);
    std::transform(iq.begin(),iq.end(),scratch_.begin(),[](cf32 s){return s.imag();});
    imag_.process(scratch_.data(),iq.size(),q_);
    for (size_t k=0; k<i_.size(); ++k) {
        delay_[cursor_]={i_[k],q_[k]};
        cursor_=(cursor_+1)%fftLength;
        if (cursor_%hop==0) transform();
    }
}
} // namespace sdrx::radio
