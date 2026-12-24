// SPDX-License-Identifier: GPL-3.0-or-later
#include "analysis/Alignment.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace sdrx::audio {
DelayEstimate estimateDelay(std::span<const Stereo> y,std::span<const Stereo> x,Component component,unsigned rate) {
    const auto n=y.size();
    if (x.size()!=n || n<256 || n>65536 || rate<8000 || rate>192000) return {};
    const auto size=2*std::bit_ceil(n);
    RealFft fft(size);
    std::vector<float> data(size);
    std::vector<cf32> signal(size/2+1),reference(size/2+1);
    std::vector<double> a(n+1),b(n+1);
    auto transform=[&](std::span<const Stereo> samples,std::vector<cf32>& spectrum,std::vector<double>& energy) {
        double dc=0;
        for (auto v:samples) dc+=sample(v,component);
        dc/=n;
        for (std::size_t i=0;i<n;++i) {
            const auto value=sample(samples[i],component)-dc;
            data[i]=float(value);
            energy[i+1]=energy[i]+value*value;
        }
        fft.forward(data.data(),spectrum.data());
    };
    transform(y,signal,a);
    transform(x,reference,b);
    if (!(a.back()>1e-12*n && b.back()>1e-12*n)) return {};
    // Zero pad in both domains. Padding before the first FFT prevents
    // wraparound. Padding the cross spectrum gives 1/8-sample lag spacing.
    constexpr int up=8;
    const int padded=int(size*up);
    RealFft interpolator(padded);
    std::vector<cf32> cross(padded/2+1);
    for (std::size_t k=1;k<signal.size();++k) cross[k]=signal[k]*std::conj(reference[k]);
    cross[size/2]*=.5f;
    data.resize(padded);
    interpolator.inverse(cross.data(),data.data());
    const int limit=up*std::min(int(n/3),int(rate/10));
    auto score=[&](int tick) {
        const int lag=int(std::round(double(tick)/up));
        const auto ey=lag>0 ? a[n]-a[lag] : a[n+lag];
        const auto ex=lag<0 ? b[n]-b[-lag] : b[n-lag];
        if (ey<.1*a.back() || ex<.1*b.back()) return 0.;
        return up*std::abs(double(data[tick<0 ? padded+tick : tick]))/std::sqrt(ey*ex);
    };
    int peak=0;
    double maximum=0,runner=0;
    for (int i=-limit;i<=limit;++i) {
        const auto v=score(i);
        if (v>maximum) {maximum=v;peak=i;}
    }
    for (int i=-limit;i<=limit;i+=up)
        if (std::abs(i-peak)>up*std::max(4,int(rate/2000))) runner=std::max(runner,score(i));
    const auto left=score(peak-1),right=score(peak+1),curve=left+right-2*maximum;
    const auto delta=curve< -1e-12 ? std::clamp(.5*(left-right)/curve,-.5,.5) : 0.;
    return {(peak+delta)/up,std::min(1.,maximum),maximum>=.45 && runner<maximum*.92 && std::abs(peak)<limit};
}

void Alignment::reset(double delay) {
    if (!std::isfinite(delay) || std::abs(delay)>19200.) throw std::invalid_argument("Invalid alignment delay");
    positive_=delay>=0;
    const auto nearest=std::round(std::abs(delay));
    auto fraction=std::abs(delay)-nearest;
    if (std::abs(fraction)<.002) fraction=0;
    integer_.assign(std::size_t(nearest),{});
    common_.assign(fraction==0 ? 0 : 15,{});
    pos_=head_=shared_=0;
    warmup_=integer_.size()+2*common_.size();
    if (common_.empty()) return;
    history_={};
    // Use a common 15-frame causal delay and a 31-tap windowed sinc on
    // the earlier branch. Relative delay is nearest + fractional part.
    double sum=0;
    for (int k=0;k<31;++k) {
        const double t=k-15.-fraction;
        const double window=.42-.5*std::cos(kTwoPi*k/30)+.08*std::cos(2*kTwoPi*k/30);
        taps_[k]=float(window*std::sin(kPi*t)/(kPi*t));
        sum+=taps_[k];
    }
    for (float& tap:taps_) tap/=float(sum);
}

bool Alignment::push(Stereo& y,Stereo& x) noexcept {
    auto& early=positive_ ? x : y;
    auto& late=positive_ ? y : x;
    if (!integer_.empty()) {
        std::swap(early,integer_[pos_]);
        pos_=(pos_+1)%integer_.size();
    }
    if (!common_.empty()) {
        std::swap(late,common_[shared_]);
        shared_=(shared_+1)%common_.size();
        history_[head_]=history_[head_+31]=early;
        head_=(head_+1)%31;
        early={};
        for (unsigned k=0;k<31;++k) {
            const auto& frame=history_[head_+30-k];
            early.left+=frame.left*taps_[k];
            early.right+=frame.right*taps_[k];
        }
    }
    if (!warmup_) return true;
    --warmup_;
    return false;
}
} // namespace sdrx::audio
