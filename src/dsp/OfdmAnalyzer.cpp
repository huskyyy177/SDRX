// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/OfdmAnalyzer.h"
#include "dsp/Fft.h"
#include "dsp/DspUtil.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>

namespace sdrx {
namespace {
struct Moment {
    std::complex<double> xy{};
    double energy=0;
    Moment& operator+=(const Moment& b) { xy+=b.xy; energy+=b.energy; return *this; }
    Moment& operator-=(const Moment& b) { xy-=b.xy; energy-=b.energy; return *this; }
    double rho() const {return std::abs(xy)/std::max(1e-24,energy);}
};
void timing(std::span<const cf32> data,int n,std::vector<Moment>& folded,OfdmResult& best,int divisor) {
    const int cp=n/divisor,period=n+cp;
    const int cycles=(int(data.size())-n)/period;
    if (cp<4 || cycles<4) return;
    // Fold only whole periods. Do not bias the candidate towards the
    // start of the capture when it begins partway through a symbol.
    folded.assign(period,{});
    for (int i=0;i<cycles*period;++i) {
        auto& m=folded[i%period];
        m.xy+=std::conj(std::complex<double>(data[i]))*std::complex<double>(data[i+n]);
        m.energy+=.5*(std::norm(data[i])+std::norm(data[i+n]));
    }
    Moment all,inside;
    for (auto& b:folded) all+=b;
    if (!(all.energy>1e-15)) return;
    for (int i=0;i<cp;++i) inside+=folded[i];
    for (int i=0;i<period;++i) {
        auto outside=all;
        outside-=inside;
        const auto rho=inside.rho();
        const auto contrast=rho-outside.rho();
        if (rho>.62 && contrast>std::max(.45,best.contrast) && inside.energy>.2*all.energy*cp/period &&
            outside.energy>.3*all.energy) {
            // A single repeated burst is insufficient. Most symbols must
            // agree in both phase and repetition, even on a quiet band.
            const int complete=(int(data.size())-i)/period;
            if (complete>=4) {
                int consistent=0;
                const auto rotation=std::polar(1.,-std::arg(inside.xy));
                for (int j=i;j+period<=int(data.size());j+=period) {
                    Moment m;
                    for (int k=j;k<j+cp;++k) {
                        m.xy+=std::conj(std::complex<double>(data[k]))*std::complex<double>(data[k+n]);
                        m.energy+=.5*(std::norm(data[k])+std::norm(data[k+n]));
                    }
                    consistent+=m.energy>.02*inside.energy/cycles && (rotation*m.xy).real()>.42*m.energy;
                }
                if (consistent*4>=3*complete) {
                    best.useful=n;best.prefix=cp;best.first=i;best.symbols=complete;
                    best.correlation=std::min(1.,rho);best.contrast=contrast;
                    best.offsetHz=std::arg(inside.xy)*best.rate/(kTwoPi*n);
                }
            }
        }
        inside-=folded[i];
        inside+=folded[(i+cp)%period];
    }
}

void cyclic(std::span<const cf32> data,OfdmResult& r) {
    // R_x(alpha, lag) is the Fourier transform of the lag product.
    // Remove its time mean to suppress the stationary component at DC.
    const auto n=std::bit_floor(std::min<std::size_t>(16384,data.size()-r.lag));
    if (n<512) return;
    Fft transform(n);
    auto* x=transform.input();
    std::complex<double> mean{};
    for (std::size_t i=0;i<n;++i) {
        x[i]=data[i+r.lag]*std::conj(data[i]);
        mean+=x[i];
    }
    mean/=double(n);
    const auto window=makeWindow(n,WindowType::Hann);
    double scale=0;
    for (std::size_t i=0;i<n;++i) {
        const auto w=window[i];
        scale+=.5*w*(std::norm(data[i+r.lag])+std::norm(data[i]));
        x[i]=(x[i]-cf32(mean))*w;
    }
    if (!(scale>1e-15)) return;
    const auto* spectrum=transform.executePrepared();
    r.cycleStep=r.rate/n;
    r.cyclicDbTrace.resize(n/2+1);
    for (std::size_t k=0;k<=n/2;++k) {
        const auto p=std::max(std::norm(spectrum[k]),std::norm(spectrum[(n-k)%n]));
        const auto db=powerToDb(p/(scale*scale));
        r.cyclicDbTrace[k]=float(db);
        if (k>1 && db>r.cyclicDb) {
            r.cyclicDb=db;
            r.cyclicHz=r.cycleStep*k;
        }
    }
}
} // namespace

bool OfdmSettings::valid() const {
    return (!useful || (useful>=32 && useful<=4096 && std::has_single_bit(unsigned(useful)))) &&
        (!divisor || (divisor>=4 && divisor<=32 && std::has_single_bit(unsigned(divisor)))) &&
        (!divisor || !useful || useful/divisor>=4) && lag>=-1 && lag<=4096;
}

OfdmResult analyzeOfdm(std::span<const cf32> samples,double rate,OfdmSettings settings) {
    if (!settings.valid() || samples.size()<8192 || samples.size()>65536 || !(rate>0 && rate<=1.e9)) return {};
    double power=0,peak=0;
    for (auto x:samples) {
        const double p=std::norm(x);
        if (!std::isfinite(p)) return {};
        power+=p;peak=std::max(peak,p);
    }
    if (!(power>samples.size()*1.e-14)) return {};
    OfdmResult result;
    result.rate=rate;
    result.paprDb=powerToDb(peak*samples.size()/power);
    std::vector<Moment> folded;
    for (int n=32;n<=4096;n*=2) {
        if (settings.useful && settings.useful!=n) continue;
        for (int d:{4,8,16,32}) if (!settings.divisor || settings.divisor==d) timing(samples,n,folded,result,d);
    }
    result.lag=settings.lag<0 ? result.useful : settings.lag;
    cyclic(samples,result);
    if (!result.locked()) return result;
    const auto n=result.useful,period=n+result.prefix;
    Fft fft(n);
    std::vector<double> powers(n);
    result.grid.reserve(n*result.symbols);
    const auto omega=-kTwoPi*result.offsetHz/rate;
    for (int i=result.first;i+period<=int(samples.size());i+=period) {
        const auto first=i+result.prefix;
        for (int k=0;k<n;++k) fft.input()[k]=samples[first+k]*cf32(std::polar(1.,omega*(first+k)));
        const auto* bins=fft.executePrepared();
        for (int k=0;k<n;++k) {
            const auto v=bins[(k+n/2)%n]/float(n);
            result.grid.push_back(v);
            powers[k]+=std::norm(v);
        }
    }
    for (double p:powers) result.carriersDb.push_back(float(powerToDb(p/result.symbols)));
    return result;
}
} // namespace sdrx
