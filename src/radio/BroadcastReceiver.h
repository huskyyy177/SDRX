#pragma once
#include "core/Types.h"
#include "dsp/Resampler.h"
#include <deque>
#include <filesystem>
#include <memory>
#include <span>

namespace sdrx::radio {
enum class Broadcast { Dab, Drm };
class BroadcastReceiver {
public:
    static bool available(Broadcast type);
    BroadcastReceiver(Broadcast type,double rate,const std::string& service);
    ~BroadcastReceiver();
    void feed(std::span<const cf32> iq,std::string& status);
    void render(std::vector<float>& stereo);
    std::uint64_t audioFrames() const { return frames_; }
    std::uint64_t dropped() const { return dropped_; }
    std::size_t buffered() const { return pending_.size()/2; }
private:
    std::uint64_t dropped_=0;
    Broadcast type_;
    void* state_{};
    RationalResampler inputI_,inputQ_;
    std::vector<float> i_,q_,left_,right_,baseband_;
    std::unique_ptr<RationalResampler> audioL_,audioR_;
    std::deque<float> pending_;
    std::uint64_t frames_=0;
};
class DrmWriter {
public:
    DrmWriter(const std::filesystem::path& file,double tone,const std::string& text,int rate);
    ~DrmWriter();
    cf32 next();
    static bool available();
private:
    void* state_{};
    RationalResampler real_,imag_;
    std::vector<cf32> input_ = std::vector<cf32>(19200);
    std::vector<float> scratch_,i_,q_;
    size_t cursor_=0;
};
}
