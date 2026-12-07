#pragma once
#include "dsp/Fft.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

namespace sdrx {
struct TimeLag { double samples, coherence; };
// Linear cross-correlation. Positive lag means the signal arrived later at B.
inline std::optional<TimeLag> correlateIq(std::span<const cf32> a, std::span<const cf32> b, int maxLag) {
    const int n=int(a.size());
    if (n<512 || n>65536 || b.size()!=a.size() || maxLag<1 || maxLag>n/4) return {};
    int size=1; while (size<2*n) size*=2;
    std::vector<cf32> fa(size),fb(size);
    std::complex<double> ma{},mb{};
    for (int i=0;i<n;++i) { ma+=std::complex<double>(a[i]); mb+=std::complex<double>(b[i]); }
    const cf32 avgA=cf32(ma/double(n)), avgB=cf32(mb/double(n));
    std::vector<double> ea(n+1),eb(n+1);
    for (int i=0;i<n;++i) { fa[i]=a[i]-avgA; fb[i]=b[i]-avgB; ea[i+1]=ea[i]+std::norm(fa[i]); eb[i+1]=eb[i]+std::norm(fb[i]); }
    if (!(ea.back()>1e-12 && eb.back()>1e-12)) return {};
    Fft fft(size); fft.forward(fa.data()); fft.forward(fb.data());
    for (int i=0;i<size;++i) fa[i]=std::conj(fb[i])*fa[i];
    fft.forward(fa.data());
    std::vector<double> peaks(2*maxLag+1);
    for (int lag=-maxLag;lag<=maxLag;++lag) {
        const int lo=std::max(0,-lag), hi=std::min(n,n-lag);
        const double norm=std::sqrt((ea[hi]-ea[lo])*(eb[hi+lag]-eb[lo+lag]));
        peaks[lag+maxLag]=norm>1e-12 ? std::abs(fa[(size+lag)%size])/(size*norm) : 0;
    }
    const int i=int(std::max_element(peaks.begin(),peaks.end())-peaks.begin());
    if (!i || i+1==int(peaks.size()) || peaks[i]<.25) return {};
    for (int j=0;j<int(peaks.size());++j) if (std::abs(j-i)>3 && peaks[j]>.88*peaks[i]) return {};
    const double curvature=2*peaks[i]-peaks[i-1]-peaks[i+1];
    const double fraction=curvature>1e-10 ? .5*(peaks[i+1]-peaks[i-1])/curvature : 0;
    return TimeLag{i-maxLag+fraction,std::min(1.,peaks[i])};
}
}
