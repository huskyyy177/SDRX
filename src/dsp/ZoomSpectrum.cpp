// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/ZoomSpectrum.h"
#include "dsp/DspUtil.h"
#include "dsp/StreamKernels.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>

namespace sdrx {

bool ZoomSettings::valid() const noexcept {
    return std::abs(offsetHz)<=20e6 && spanHz>=10 && spanHz<=20e6 &&
           rbwHz>=.01 && rbwHz<=1e5 && vbwHz>=0 && vbwHz<=50 &&
           detector>=Detector::Peak && detector<=Detector::Average &&
           measurement>=ZoomMeasurement::Spectrum && measurement<=ZoomMeasurement::Noise;
}

ZoomPlan ZoomDdc::plan(double rate, double shift, const ZoomSettings& s) {
    if (!s.valid() || !(rate>0 && rate<=1e9) ||
        !(std::abs(s.offsetHz-shift)+s.spanHz*.5<=rate*.5)) return {};
    // The retained interval ends at 0.36 Fs' or earlier. The nearest
    // folding image begins at 0.64 Fs'. No zero padding for resolution.
    // A coarse requested RBW must not shrink a narrow view to one point.
    // Keep at least 32 resolution elements across the selected interval.
    const auto rbw=std::min(s.rbwHz,s.spanHz/32.);
    const double target = std::max(s.spanHz/.72, 64*rbw);
    unsigned total = 1;
    while (rate>=2*target) {
        const auto d=std::min(8u,unsigned(std::floor(rate/target)));
        total*=d;
        rate/=d;
    }
    const auto need=std::clamp(std::ceil(1+1.5*rate/rbw),128.,16384.);
    return {rate,total,std::bit_ceil(std::size_t(need))};
}

ZoomDdc::ZoomDdc(double rate, double shift, const ZoomSettings& s) : plan_(plan(rate,shift,s)) {
    if (!plan_.size) return;
    mixer_.setFrequency(rate,s.offsetHz-shift);
    unsigned remaining=plan_.factor;
    while (remaining>1) {
        const auto d=std::min(8u,remaining);
        const auto length=32*d+1;
        stages_.emplace_back(designLowpass(length,.5/d,WindowType::BlackmanHarris),d);
        warmup_=(warmup_+length-1+d-1)/d;
        remaining/=d;
    }
}

std::span<const cf32> ZoomDdc::process(std::span<const cf32> x) {
    if (!plan_.size || x.empty()) return {};
    unsigned next=0;
    if (mixer_.frequency()!=0) {
        scratch_[0].resize(x.size());
        mixer_.mix(x.data(),scratch_[0].data(),x.size());
        x=scratch_[0];
        next=1;
    }
    for (auto& stage:stages_) {
        stage.process(x.data(),x.size(),scratch_[next]);
        x=scratch_[next];
        next^=1;
    }
    const auto skip=std::min(x.size(),warmup_);
    warmup_-=skip;
    return x.subspan(skip);
}

ZoomTrace ZoomSpectrum::measure(std::span<const cf32> x,double rate,std::uint64_t end,const ZoomSettings& s) {
    ZoomTrace result;
    const auto n=x.size();
    if (n<128 || n>16384 || !std::has_single_bit(n) || !s.valid() || !(rate>=s.spanHz && rate<=1e9)) return result;
    if (!fft_ || fft_->size()!=n) {
        fft_.emplace(n);
        window_=makeWindow(n,WindowType::Hann);
        const auto gain=std::accumulate(window_.begin(),window_.end(),0.);
        scale_=1./(gain*gain);
        reset();
    }
    if (!settings_.samePassband(s) || settings_.vbwHz!=s.vbwHz || rate_!=rate || end<last_) reset();
    settings_=s; rate_=rate;
    detail::streamKernels().windowIq(x.data(),window_.data(),fft_->input(),n);
    const auto* freq=fft_->executePrepared();
    const auto step=rate/n;
    const int half=std::min(int(n/2),int(std::floor(.5*s.spanHz/step)));
    const int right=std::min(half,int(n/2)-1);
    result.firstHz=s.offsetHz-half*step;
    result.lastHz=s.offsetHz+right*step;
    result.db.resize(half+right+1);
    video_.resize(result.db.size());
    double alpha=1;
    if (last_ && end==last_) {
        // Re-rendering a held acquisition must not advance the video filter.
        alpha=0;
        result.videoHz=lastVideoHz_;
    } else if (last_ && s.vbwHz>0) {
        const double interval=(end-last_)/rate;
        // Exact -3 dB cutoff of a one-pole discrete-time low pass, limited
        // by the observed update cadence (the UI can skip old windows).
        result.videoHz=std::min(.5/interval,s.vbwHz);
        const auto c=1-std::cos(kTwoPi*interval*result.videoHz);
        alpha=std::sqrt(c*c+2*c)-c;
    }
    last_=end;
    lastVideoHz_=result.videoHz;
    for (int k=-half;k<=right;++k) {
        const auto power=std::norm(std::complex<double>(freq[k<0 ? int(n)+k : k]))*scale_;
        if (!std::isfinite(power)) { reset(); return {}; }
        auto& smoothed=video_[k+half];
        smoothed+=alpha*(power-smoothed);
        result.db[k+half]=float(powerToDb(smoothed));
    }
    auto peak=std::max_element(result.db.begin(),result.db.end());
    double delta=0;
    result.peakDb=*peak;
    if (peak!=result.db.begin() && peak+1!=result.db.end()) {
        const double curve=peak[-1]+peak[1]-2.*peak[0];
        if (curve < -1e-8) {
            delta=std::clamp(.5*(peak[-1]-peak[1])/curve,-.5,.5);
            result.peakDb+=.25*(peak[1]-peak[-1])*delta;
        }
    }
    result.peakHz=result.firstHz+(double(peak-result.db.begin())+delta)*step;
    // Instrument readings always use the current raw window. A display
    // detector or video smoother cannot manufacture a coherent pair.
    if (s.measurement==ZoomMeasurement::Carrier || s.measurement==ZoomMeasurement::TwoTone) {
        auto strongest=[&](int except) {
            int index=half+1;
            double max=1.e-25;
            for (int k=-half;k<=right;++k) {
                if (std::abs(k-except)<8) continue;
                const double power=std::norm(freq[k<0 ? n+k : k]);
                if (power>max) {max=power;index=k;}
            }
            return index;
        };
        const auto first=strongest(-int(n)*2);
        if (s.measurement==ZoomMeasurement::Carrier) {
            if (first<=right) result.carrier=measurement::carrier(x,rate,first*step,s.spanHz);
        } else if (first<=right) {
            const auto second=strongest(first);
            const auto a=std::min(first,second)*step,b=std::max(first,second)*step;
            if (second<=right && 2*a-b>=-.5*s.spanHz && 2*b-a<=.5*s.spanHz)
                result.intermod=measurement::twoTones(x,rate,a,b);
        }
    } else if (s.measurement==ZoomMeasurement::Noise && video_.size()>=32) {
        // Linear mean, normalized to a one-hertz noise bandwidth. Include
        // all spurs: the user must terminate the input to measure noise.
        const auto mean=std::accumulate(video_.begin(),video_.end(),0.)/video_.size();
        if (mean>1.e-25) result.densityDbHz=powerToDb(mean/(1.5*rate/(n-1)));
    }
    return result;
}

std::vector<float> ZoomTrace::display(std::size_t columns,Detector detector) const {
    columns=std::min(columns,db.size());
    if (columns==db.size()) return db;
    std::vector<float> out(columns);
    for (std::size_t col=0;col<columns;++col) {
        const auto start=db.begin()+col*db.size()/columns;
        const auto stop=db.begin()+(col+1)*db.size()/columns;
        if (detector==Detector::Peak) out[col]=*std::max_element(start,stop);
        else if (detector==Detector::Sample) out[col]=start[(stop-start)/2];
        else {
            const auto scale=detector==Detector::Rms ? 10. : 20.;
            double sum=0;
            for (auto it=start;it!=stop;++it) sum+=std::pow(10.,*it/scale);
            out[col]=float(scale*std::log10(sum/(stop-start)));
        }
    }
    return out;
}
} // namespace sdrx
