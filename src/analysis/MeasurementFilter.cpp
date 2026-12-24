#include "analysis/MeasurementFilter.h"
#include "core/Types.h"
#include <cmath>
#include <stdexcept>

namespace sdrx::audio {

MeasurementFilter::MeasurementFilter(const FilterSettings& s,double sampleRate) {
    if (s.mode == FilterMode::Off) return;
    const auto valid=[sampleRate](double hz){return hz>=20 && hz<sampleRate*.5;};
    if (s.mode<FilterMode::Off || s.mode>FilterMode::Notch ||
        (s.mode==FilterMode::BandPass && !(s.highpassHz<s.lowpassHz)) ||
        (s.mode==FilterMode::Notch && !(s.widthHz>=5 && s.widthHz<=4000 && s.widthHz<sampleRate*.5)))
        throw std::invalid_argument("Invalid audio measurement filter");
    const auto add=[this,valid,sampleRate](FilterMode mode,double hz,double width=0.) {
        if (!valid(hz)) throw std::invalid_argument("Invalid measurement filter frequency");
        auto& b = filters_[count_++];
        const double omega=kTwoPi*hz/sampleRate;
        // Two-pole Butterworth high/low passes. The notch uses the exact
        // digital -3 dB width rather than a small-bandwidth approximation.
        const double alpha=mode==FilterMode::Notch ? std::tan(kPi*width/sampleRate) :
                           std::sin(omega)/std::sqrt(2.);
        const auto scale=1./(1.+alpha);
        const auto c=std::cos(omega);
        b.a1=-2.*c*scale;
        b.a2=(1.-alpha)*scale;
        if (mode==FilterMode::Notch) {
            b.b0=b.b2=scale;
            b.b1=b.a1;
        } else {
            const double sign=mode==FilterMode::LowPass ? 1. : -1.;
            b.b0=b.b2=.5*(1.-sign*c)*scale;
            b.b1=sign*2.*b.b0;
        }
    };
    if (s.mode==FilterMode::HighPass || s.mode==FilterMode::BandPass) add(FilterMode::HighPass,s.highpassHz);
    if (s.mode==FilterMode::LowPass || s.mode==FilterMode::BandPass) add(FilterMode::LowPass,s.lowpassHz);
    if (s.mode==FilterMode::Notch) add(FilterMode::Notch,s.notchHz,s.widthHz);
}

void MeasurementFilter::reset() {
    for (auto& f:filters_) f.left=f.right={};
}

float MeasurementFilter::Biquad::run(float x, State& state) const noexcept {
    const double y=b0*x+state.z1;
    state.z1=b1*x-a1*y+state.z2;
    state.z2=b2*x-a2*y;
    return float(y);
}

Stereo MeasurementFilter::process(Stereo x) noexcept {
    for (unsigned i=0;i<count_;++i) {
        auto& b=filters_[i];
        x.left=b.run(x.left,b.left);
        x.right=b.run(x.right,b.right);
    }
    return x;
}

} // namespace sdrx::audio
