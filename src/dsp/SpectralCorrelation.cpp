// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/SpectralCorrelation.h"
#include "dsp/DspUtil.h"
#include "dsp/Fft.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>

namespace sdrx {
bool ScfSettings::valid() const noexcept {
    return (bins==64 || bins==128 || bins==256 || bins==512) &&
           (zoom==0 || zoom==1 || zoom==4 || zoom==16) && focusHz>=0 && focusHz<=1.e9;
}

bool SpectralCorrelation::contains(int row,int column) const noexcept {
    if (row<0 || row>=bins || column<0 || column>=bins) return false;
    const auto f=frequency(column), half=alpha(row)*.5;
    return f-half>=-.5*rate && f+half<.5*rate;
}

namespace {
struct Pair {
    std::complex<double> cross{};
    double plus=0,minus=0;
    void add(std::complex<double> xp,std::complex<double> xm,std::complex<double> phase) {
        cross+=phase*xp*std::conj(xm);
        plus+=std::norm(xp);
        minus+=std::norm(xm);
    }
};

void normalize(SpectralCorrelation& result,const std::vector<Pair>& pairs,double scale,double floor) {
    double largest=0;
    result.density.resize(pairs.size());
    result.coherence.assign(pairs.size(),-1);
    for (int i=0;i<int(pairs.size());++i) {
        const auto& p=pairs[i];
        result.density[i]=cf32(p.cross*scale);
        if (std::min(p.plus,p.minus)<=floor) continue;
        const double crossPower=std::norm(p.cross);
        result.coherence[i]=float(std::clamp(crossPower/(p.plus*p.minus),0.,1.));
        if ((result.firstAlphaHz>0 || i>=result.bins) && crossPower>largest) {
            largest=crossPower;
            result.peak=i;
        }
    }
}

// Frequency-smoothed cyclic periodogram. A long transform resolves narrow
// cycle lines missed by the coarse overview. Padding by two gives exact
// half-bin sidebands on odd alpha rows. The smoothing cells are centered on
// their displayed frequencies, with half a bin on either side at the edges.
SpectralCorrelation focused(std::span<const cf32> iq,double rate,ScfSettings settings) {
    const int n=settings.bins, length=int(std::bit_ceil(iq.size()));
    const int width=length/n;
    const int center=int(std::round(std::min(1.,settings.focusHz/rate)*length));
    const int first=std::clamp(center-n/2,0,length-n);
    SpectralCorrelation result;
    result.bins=n;
    result.rate=rate;
    result.frames=1;
    result.frequencyAverages=width;
    result.rbwHz=result.binHz=rate/n;
    result.alphaHz=rate/length;
    result.firstAlphaHz=first*result.alphaHz;
    const auto w=makeWindow(iq.size(),WindowType::Hann);
    const auto energy=std::inner_product(w.begin(),w.end(),w.begin(),0.);
    Fft fft(2*length);
    auto* in=fft.input();
    for (std::size_t j=0;j<iq.size();++j) in[j]=iq[j]*w[j];
    std::fill(in+iq.size(),in+2*length,cf32{});
    const auto* spectrum=fft.executePrepared();
    std::vector<Pair> pairs(n*n);
    double floor=0;
    const int mask=2*length-1;
    for (int row=0;row<n;++row) {
        const int a=first+row;
        for (int col=0;col<n;++col) {
            if (!result.contains(row,col)) continue;
            const int base=(2*col-n)*width;
            auto& p=pairs[row*n+col];
            int count=0;
            // Midpoints of width equally spaced sub-bins. For nonzero
            // alpha truncate at the sampled band instead of wrapping.
            for (int j=base-width+1;j<base+width;j+=2) {
                if (a && (j-a< -length || j+a>=length)) continue;
                p.add(spectrum[(j+a)&mask],spectrum[(j-a)&mask],1.);
                ++count;
            }
            if (!count) continue;
            p.cross/=double(count);
            p.plus/=count;
            p.minus/=count;
            floor=std::max(floor,std::max(p.plus,p.minus)*1.e-10);
        }
    }
    normalize(result,pairs,1./(rate*energy),floor);
    return result;
}
} // namespace

SpectralCorrelation estimateScf(std::span<const cf32> iq,double rate,ScfSettings settings) {
    const int n=settings.bins;
    if (!settings.valid() || !(rate>=1. && rate<=1.e9) || iq.size()>65536 ||
        iq.size()<std::size_t(std::max(8*n,2*n*settings.zoom))) return {};
    double energy=0;
    for (const auto z:iq) energy+=std::norm(std::complex<double>(z));
    if (!std::isfinite(energy) || !(energy>1.e-14*iq.size()) || energy>1.e24*iq.size()) return {};
    if (settings.zoom==0) return focused(iq,rate,settings);

    // Time-smoothed cyclic periodogram. Zero padding places both sidebands at
    // exact DFT indices, including odd rows. It does not narrow the Hann ENBW.
    const int hop=n/2, stride=2*settings.zoom, size=n*stride;
    SpectralCorrelation result;
    result.bins=n;
    result.rate=rate;
    result.binHz=rate/n;
    result.alphaHz=rate/(n*settings.zoom);
    result.frames=1+(int(iq.size())-n)/hop;
    auto w=makeWindow(n,WindowType::Hann);
    const auto sum=std::accumulate(w.begin(),w.end(),0.);
    const auto squares=std::inner_product(w.begin(),w.end(),w.begin(),0.);
    result.rbwHz=rate*squares/(sum*sum);
    std::vector<Pair> pairs(n*n);
    std::vector<cf32> shifted(size);
    Fft fft(size);
    for (int frame=0;frame<result.frames;++frame) {
        const int start=frame*hop;
        auto* in=fft.input();
        for (int j=0;j<n;++j) in[j]=iq[start+j]*w[j];
        std::fill(in+n,in+size,cf32{});
        const auto* fftBins=fft.executePrepared();
        std::rotate_copy(fftBins,fftBins+size/2,fftBins+size,shifted.begin());
        for (int a=0;a<n;++a) {
            // The STFT uses local sample indices. Restore the global alpha
            // phase before averaging so successive windows add coherently.
            const auto phase=std::polar(1.,-kTwoPi*((frame*a)%stride)/stride);
            const int lo=(a+stride-1)/stride, hi=(size-1-a)/stride;
            for (int col=lo;col<=hi;++col) {
                pairs[a*n+col].add(shifted[col*stride+a],shifted[col*stride-a],phase);
            }
        }
    }
    const double scale=1./(rate*squares*result.frames);
    double floor=0;
    for (int col=0;col<n;++col) floor=std::max(floor,pairs[col].plus*1.e-10);
    normalize(result,pairs,scale,floor);
    return result;
}
} // namespace sdrx
