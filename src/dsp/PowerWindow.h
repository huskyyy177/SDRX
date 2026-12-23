#pragma once
#include "core/Types.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <span>

namespace sdrx {
// Linear power at the filtered IF, before gain, effects and demodulation.
// The DSP clock defines both settling and integration, independent of UI ticks.
struct PowerSample {
    std::uint64_t samples=0,target=0;
    double rate=0,mean=0,variance=0;
    bool complete=false,overloaded=false,interrupted=false;
};
class PowerWindow {
public:
    void begin() {
        std::lock_guard lock(mutex_);
        sample_={};m2_=0;skip_=0;armed_=true;
    }
    PowerSample result() const {std::lock_guard lock(mutex_);return sample_;}
    void interrupt(bool overload=false) {
        if (!armed_.load(std::memory_order_acquire)) return;
        std::lock_guard lock(mutex_);
        if (armed_.exchange(false)) {sample_.interrupted=true;sample_.overloaded=overload;}
    }
    void consume(std::span<const cf32> samples,double rate) {
        if (!armed_.load(std::memory_order_acquire)) return;
        std::lock_guard lock(mutex_);
        if (!armed_) return;
        if (!(rate>=1000 && rate<=1e8) || (sample_.rate && rate!=sample_.rate)) {
            sample_.interrupted=true;armed_=false;return;
        }
        if (!sample_.rate) {
            sample_.rate=rate;sample_.target=std::llround(rate*2);skip_=std::llround(.5*rate);
        }
        for (auto z:samples) {
            auto x=double(z.real()),y=double(z.imag());
            if (!(std::abs(x)<1. && std::abs(y)<1.)) {
                sample_.overloaded=true;sample_.interrupted=true;armed_=false;return;
            }
            if (skip_) {--skip_;continue;}
            const double power=x*x+y*y,delta=power-sample_.mean;
            sample_.mean+=delta/double(++sample_.samples);
            m2_+=delta*(power-sample_.mean);
            if (sample_.samples==sample_.target) {sample_.complete=true;armed_=false;break;}
        }
        if (sample_.samples>1) sample_.variance=std::max(0.,m2_/(sample_.samples-1));
    }
private:
    std::atomic<bool> armed_{false};
    mutable std::mutex mutex_;
    PowerSample sample_{};
    std::uint64_t skip_=0;
    double m2_=0;
};
} // namespace sdrx
