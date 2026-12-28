// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/SignalSurvey.h"
#include "dsp/DspUtil.h"
#include "dsp/Fft.h"
#include "dsp/Fir.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>

namespace sdrx {
std::vector<SurveyPeak> findSignals(std::span<const cf32> iq, double rate, double center,
                                    double minimumSnr, std::span<const SurveyPeak> cfar) {
    if (iq.size()<2048 || !(rate>=1000 && rate<=1e8 && center>0 && center<1e10) ||
        !(minimumSnr>=3 && minimumSnr<=120)) return {};
    // A robust passband floor complements local CA-CFAR, whose training cells
    // can themselves be inside a wide signal. Integrate in linear power.
    const auto n=std::bit_floor(std::min<std::size_t>(16384,iq.size()/4));
    const double bin=rate/double(n);
    const auto window=makeWindow(n,WindowType::BlackmanHarris);
    const auto gain=std::accumulate(window.begin(),window.end(),0.);
    const auto count=std::min<std::size_t>(24,iq.size()/n);
    Fft fft(n);
    std::vector<double> power(n);
    for (std::size_t j=0;j<count;++j) {
        const auto block=iq.subspan(j*(iq.size()-n)/(count-1),n);
        auto in=fft.input();
        for (std::size_t i=0;i<n;++i) in[i]=block[i]*window[i];
        const auto out=fft.executePrepared();
        for (std::size_t i=0;i<n;++i) {
            const double p=std::norm(out[(i+n/2)%n]);
            if (!std::isfinite(p)) return {};
            power[i]+=p/(count*gain*gain);
        }
    }
    auto sorted=power;
    std::nth_element(sorted.begin(),sorted.begin()+n/2,sorted.end());
    const double floor=std::max(1e-18,sorted[n/2]);
    const double threshold=floor*std::pow(10.,minimumSnr*.1);
    // Fill narrow spectral holes and join modulation sidebands. Leave a guard
    // at both Nyquist edges where a complete channel cannot be observed.
    const auto bridge=std::clamp<std::size_t>(std::size_t(1250/bin),3,96);
    std::vector<SurveyPeak> result;
    for (std::size_t i=2;i+2<n;) {
        if (power[i]<=floor*4) {++i;continue;}
        const auto start=i;
        auto last=i,peak=i;
        double sum=0,moment=0;
        while (i+2<n && i<=last+bridge) {
            if (power[i]>floor*4) {
                last=i;
                if (power[i]>power[peak]) peak=i;
                sum+=power[i]-floor;
                moment+=(power[i]-floor)*i;
            }
            ++i;
        }
        if (power[peak]<threshold || power[peak]<1e-15) continue;
        const double hz=center+(moment/sum-.5*n)*bin;
        if (!(hz>0 && hz<1e10)) continue;
        result.push_back({hz,(last+1-start)*bin,10*std::log10(power[peak]),
                          10*std::log10(power[peak]/floor),bin,0});
    }
    for (auto event:cfar) {
        if (!(event.snrDb>=minimumSnr && event.hz>0 && event.widthHz>0 && event.windows>=2 &&
              std::abs(event.hz-center)+.5*event.widthHz<.5*rate)) continue;
        auto found=std::find_if(result.begin(),result.end(),[&](const SurveyPeak& p) {
            return std::abs(p.hz-event.hz)<=.6*p.widthHz+std::max({bridge*bin,2*event.binHz,event.widthHz});
        });
        if (found==result.end()) result.push_back(event);
        else found->windows=std::max(found->windows,event.windows);
    }
    std::stable_sort(result.begin(),result.end(),[](auto& a,auto& b){return a.peakDb>b.peakDb;});
    if (result.size()>32) result.resize(32);
    return result;
}

Baseband isolateSignal(std::span<const cf32> iq,double rate,double shift,double width,double minimumRate,SnapshotEdges edges) {
    if (iq.empty() || !(rate>=1000 && rate<=1e8 && width>0 && minimumRate>=0 &&
        minimumRate<=rate && std::abs(shift)+width*.5<=rate*.5)) return {};
    // Decimate in stages. Do not discard a decoder's minimum input rate
    // simply because a carrier is narrow.
    const double target=std::max({minimumRate,12000.,width*2.4});
    double firstSeconds=0;
    std::vector<cf32> buffers[2];
    unsigned next=0;
    if (shift!=0) {
        buffers[0].resize(iq.size());
        Nco(rate,shift).mix(iq.data(),buffers[0].data(),iq.size());
        iq=buffers[0];
        next=1;
    }
    auto filter=[&](unsigned taps,double cutoff,unsigned factor) {
        ComplexDecimator stage(designLowpass(taps,cutoff,WindowType::BlackmanHarris),factor);
        stage.process(iq.data(),iq.size(),buffers[next]);
        // Measurements exclude FIR transients. A decoder needs the header
        // and final symbols even when a packet fills the capture exactly.
        // Flush the group delay and retain only timestamps inside the input.
        const auto delay=(taps-1)/2;
        const bool full=edges==SnapshotEdges::FullWindow;
        if (full) {
            std::vector<cf32> zeros(delay),tail;
            stage.process(zeros.data(),zeros.size(),tail);
            buffers[next].insert(buffers[next].end(),tail.begin(),tail.end());
        }
        iq=buffers[next];
        const auto trimmed=std::min<std::size_t>(((full ? delay : taps-1)+factor-1)/factor,iq.size());
        iq=iq.subspan(trimmed);
        firstSeconds+=(trimmed*factor-.5*(taps-1))/rate;
        next^=1;
        rate/=factor;
    };
    while (rate>=2*target && !iq.empty()) {
        const auto factor=std::min(8u,unsigned(rate/target));
        filter(24*factor+1,.5/factor,factor);
    }
    if (width<rate*.82 && !iq.empty()) {
        const auto taps=2*std::clamp(unsigned(3.*rate/std::max(width,1.)),24u,160u)+1;
        filter(taps,std::min(.47,.55*width/rate+1.5/taps),1);
    }
    return {rate,{iq.begin(),iq.end()},firstSeconds};
}
} // namespace sdrx
