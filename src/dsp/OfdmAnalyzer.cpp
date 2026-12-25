// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/OfdmAnalyzer.h"
#include "dsp/Fft.h"
#include "dsp/DspUtil.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <set>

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
// Score the temporal coherence of each pilot at a proposed integer shift.
// Integer CFO advances phase over the CP as well as the useful samples.
// A static translation of the FFT bins alone would leave a phase ramp.
OfdmTracking track(const OfdmResult& r,const OfdmSettings& settings) {
    using State=OfdmTracking::State;
    using Complex=std::complex<double>;
    OfdmTracking t;
    if (settings.modulation==VectorMode::Auto) return t;
    const int n=r.useful, m=r.symbols, period=n+r.prefix;
    auto pilots=settings.pilots;
    std::sort(pilots.begin(),pilots.end(),[](auto a,auto b){return a.bin<b.bin;});
    t.state=State::Insufficient;
    if (m<6 || pilots.front().bin< -n/2 || pilots.back().bin>=n/2) return t;
    auto correction=[&](int s,int shift) {
        return std::polar(1.,-kTwoPi*shift*(r.first+r.prefix+s*period)/n);
    };
    auto polarity=[&](int s) {
        return !settings.polarity.empty() && settings.polarity[s%settings.polarity.size()]=='-' ? -1. : 1.;
    };
    auto grid=[&](int s,int bin,int shift) {
        return Complex(r.grid[s*n+n/2+bin+shift]);
    };
    const auto maxDb=*std::max_element(r.carriersDb.begin(),r.carriersDb.end());
    int best=0;
    std::vector<Complex> rotations(m);
    for (int shift=-settings.searchBins;shift<=settings.searchBins;++shift) {
        if (pilots.front().bin+shift< -n/2 || pilots.back().bin+shift>=n/2) continue;
        for (int s=0;s<m;++s) rotations[s]=correction(s,shift)*polarity(s);
        double score=0;
        int supported=0;
        for (const auto& pilot:pilots) {
            if (r.carriersDb[n/2+pilot.bin+shift]<maxDb-30) continue;
            Complex sum{};
            double power=0;
            for (int s=0;s<m;++s) {
                const auto x=grid(s,pilot.bin,shift)*rotations[s];
                sum+=x;
                power+=std::norm(x);
            }
            if (!(power>1.e-20)) continue;
            const auto rho=std::norm(sum)/(m*power);
            score+=rho;
            supported+=rho>.52;
        }
        score/=pilots.size();
        if (supported!=int(pilots.size())) continue;
        if (score>t.score) {
            t.runnerUp=t.score;
            t.score=score;
            best=shift;
        } else t.runnerUp=std::max(t.runnerUp,score);
    }
    if (t.score<.65) {t.state=State::NoMatch;return t;}
    if (t.runnerUp>t.score-.10) {t.state=State::Ambiguous;return t;}

    // Estimate H on the pilots, measure per-symbol common phase against
    // those estimates, then refit H. No payload decisions enter this fit.
    std::vector<Complex> response(pilots.size()),cpe(m,1.);
    auto pilotAt=[&](int s,std::size_t p) {
        return grid(s,pilots[p].bin,best)*rotations[s]*polarity(s)/Complex(pilots[p].reference);
    };
    for (int s=0;s<m;++s) rotations[s]=correction(s,best);
    for (int pass=0;pass<2;++pass) {
        for (std::size_t p=0;p<pilots.size();++p) {
            Complex sum{};
            for (int s=0;s<m;++s) sum+=pilotAt(s,p)*cpe[s];
            response[p]=sum/double(m);
        }
        if (pass==0) for (int s=0;s<m;++s) {
            Complex cross{};
            for (std::size_t p=0;p<pilots.size();++p)
                cross+=pilotAt(s,p)*std::conj(response[p]);
            if (std::abs(cross)<1.e-20) {t.state=State::NoMatch;return t;}
            cpe[s]=std::polar(1.,-std::arg(cross));
            t.phaseDeg.push_back(std::arg(cross)*180/kPi);
        }
    }
    t.integerOffset=best;
    t.totalHz=r.offsetHz+best*r.rate/n;
    t.kinds.assign(n,OfdmTracking::Outside);
    t.evm.assign(n,-1.f);
    t.channel.resize(n);
    t.equalized.resize(n*m);
    const Constellation table(settings.modulation);
    double errors=0,ref=0;
    std::size_t left=0;
    // Interpolate inside the pilot span only. Never wrap guard carriers or
    // report decisions on an interpolated null, silent carrier or DC.
    for (int b=pilots.front().bin;b<=pilots.back().bin;++b) {
        while (b>pilots[left+1].bin) ++left;
        const double u=double(b-pilots[left].bin)/(pilots[left+1].bin-pilots[left].bin);
        const auto h=(1.-u)*response[left]+u*response[left+1];
        const int k=b+n/2;
        const bool pilot=b==pilots[left].bin || b==pilots[left+1].bin;
        t.channel[k]=cf32(h);
        t.kinds[k]=OfdmTracking::Null;
        if (powerToDb(std::norm(h))<maxDb-40 || (!pilot && b==0)) continue;
        const double level=r.carriersDb[k+best]-powerToDb(std::norm(h));
        if (!pilot && (level< -12 || level>9)) continue;
        t.kinds[k]=pilot ? OfdmTracking::Pilot : OfdmTracking::Data;
        double e=0,power=0;
        for (int s=0;s<m;++s) {
            const auto z=grid(s,b,best)*rotations[s]*cpe[s]/h;
            t.equalized[s*n+k]=cf32(z);
            if (pilot) continue;
            const Complex ideal=table.points[table.nearest(z)];
            e+=std::norm(z-ideal);
            power+=std::norm(ideal);
        }
        if (!pilot) {
            t.evm[k]=float(100*std::sqrt(e/power));
            ++t.dataCount;
            errors+=e;
            ref+=power;
        }
    }
    t.state=State::Tracked;
    if (ref>0) t.evmPercent=100*std::sqrt(errors/ref);
    return t;
}
} // namespace

bool OfdmSettings::valid() const {
    if (scf.bins && !scf.valid()) return false;
    if (searchBins<0 || searchBins>64) return false;
    if (polarity.size()>1024 || polarity.find_first_not_of("+-")!=std::string::npos) return false;
    if (modulation!=VectorMode::Auto) {
        if (!carrierMode(modulation) || pilots.size()<2 || pilots.size()>64) return false;
        std::set<int> seen;
        const int half=useful ? useful/2 : 2048;
        for (const auto& p:pilots) {
            const auto power=std::norm(p.reference);
            if (p.bin< -half || p.bin>=half || !(power>=.01 && power<=100) || !seen.insert(p.bin).second) return false;
        }
    }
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
    if (settings.scf.bins) result.scf=estimateScf(samples,rate,settings.scf);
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
    result.tracking=track(result,settings);
    return result;
}
} // namespace sdrx
