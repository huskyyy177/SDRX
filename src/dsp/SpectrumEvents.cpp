// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/SpectrumEvents.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <limits>
#include <stdexcept>
#include <utility>

namespace sdrx {
bool CfarSettings::valid() const {
    return training>=4 && training<=128 && guard<=64 && minHits>=1 && minHits<=30 &&
           probability>=1.e-10 && probability<=.01 && holdSeconds>=0 && holdSeconds<=10;
}

SpectrumEvents::SpectrumEvents(CfarSettings options):settings(options) {
    if (!settings.valid()) throw std::invalid_argument("Invalid CFAR settings");
    // CA-CFAR threshold multiplier on the SUM, for independent exponential
    // noise samples. Window correlation makes the selected Pfa nominal.
    alpha_=std::expm1(-std::log(settings.probability)/(2*settings.training));
    events_.reserve(64);
    completed_.reserve(256);
}

void SpectrumEvents::retire(std::size_t index) {
    auto& event=events_[index];
    if (event.hits>=settings.minHits) {
        event.ended=true;
        if (completed_.size()<2048) completed_.push_back(event);
        else ++dropped;
    }
    event=events_.back();
    events_.pop_back();
}
void SpectrumEvents::finish() {
    while (!events_.empty()) retire(events_.size()-1);
    lastEnd_=0;
}
std::vector<SpectrumEvent> SpectrumEvents::drain() {
    return std::exchange(completed_,{});
}

void SpectrumEvents::observe(const SpectrumFrame& f,std::int64_t utcMs) {
    const auto& bins=f.instantaneousDb();
    const auto n=bins.size();
    const auto g=settings.guard, t=settings.training, edge=g+t;
    if (n<=2*edge || n!=f.fftSize || n>kMaxFftSize || !(f.sampleRate>0) || !std::isfinite(f.centerFrequency)
        || f.mergedFrames || !f.maxDb.empty() || f.sampleEnd<=f.sampleStart || f.sampleEnd-f.sampleStart!=n) {
        ++excluded;
        return;
    }
    if (f.rfRevision!=revision_ || f.timeEpoch!=epoch_ || f.gapBefore || f.timingUnknown || f.resetPeaks ||
        center_!=f.centerFrequency || rate_!=f.sampleRate || power_.size()!=n || window_!=f.window) finish();
    if (f.sampleEnd<=lastEnd_) return;
    center_=f.centerFrequency; rate_=f.sampleRate; window_=f.window;
    revision_=f.rfRevision; epoch_=f.timeEpoch;
    power_.resize(n);
    for (std::size_t i=0;i<n;++i) {
        if (!std::isfinite(bins[i])) {++excluded;finish();return;}
        power_[i]=std::exp2(std::clamp(double(bins[i]),-200.,80.)*.33219280948873623);
    }
    ++windows;
    const auto hz=rate_/n;
    const auto hold=std::uint64_t(std::llround(settings.holdSeconds*rate_));
    for (std::size_t i=events_.size();i-->0;) {
        const auto last=events_[i].last;
        if (f.sampleStart>last && f.sampleStart-last>hold) retire(i);
    }
    lastEnd_=f.sampleEnd;
    struct Hit { std::size_t first=0,peak=0,end=0; double snr=0; };
    std::array<Hit,64> hits{};
    std::size_t used=0;
    Hit run;
    auto close=[&] {
        if (!run.end) return;
        if (used<hits.size()) hits[used++]=run;
        else {
            auto weakest=std::min_element(hits.begin(),hits.end(),[](auto a,auto b){return a.snr<b.snr;});
            if (run.snr>weakest->snr) *weakest=run;
            ++dropped;
        }
        run={};
    };
    double sum=0;
    for (std::size_t i=edge;i<n-edge;++i) {
        // Renew immediately after a strong line exits. A small positive
        // residual can also have lost most of the reference noise floor.
        bool renew=i==edge || i%256==0;
        if (!renew) {
            const auto old=sum;
            sum+=power_[i-g-1]-power_[i-edge-1]+power_[i+edge]-power_[i+g];
            renew=sum<=old*1.e-5;
        }
        if (renew) {
            sum=std::accumulate(power_.begin()+i-edge,power_.begin()+i-g,0.)+
                std::accumulate(power_.begin()+i+g+1,power_.begin()+i+edge+1,0.);
        }
        if (power_[i]<=std::max(1e-18,alpha_*sum)) {close();continue;}
        if (!run.end) run.first=run.peak=i;
        if (power_[i]>=power_[run.peak]) {
            run.peak=i;
            run.snr=10*std::log10(power_[i]*2*t/std::max(1e-20,sum));
        }
        run.end=i+1;
    }
    close();
    std::sort(hits.begin(),hits.begin()+used,[](auto a,auto b){return a.snr>b.snr;});
    for (std::size_t h=0;h<used;++h) {
        const auto& hit=hits[h];
        const auto frequency=center_-.5*rate_+hit.peak*hz;
        const auto width=(hit.end-hit.first)*hz;
        SpectrumEvent* match=nullptr;
        double best=std::numeric_limits<double>::infinity();
        for (auto& e:events_) {
            if (e.last==f.sampleEnd) continue;
            const auto dist=std::abs(e.peakHz-frequency);
            if (dist<=std::max(2.*hz,.5*(width+e.widthHz)) && dist<best) {best=dist;match=&e;}
        }
        if (!match) {
            if (events_.size()>=64) {++dropped;continue;}
            match=&events_.emplace_back();
            match->id=nextId_++;
            match->first=f.sampleStart;
            match->utcMs=utcMs;
            match->rate=rate_; match->centerHz=center_; match->binHz=hz;
        }
        auto& event=*match;
        if (bins[hit.peak]>event.peakDb) {
            event.peakDb=bins[hit.peak];event.peakHz=frequency;event.snrDb=hit.snr;
        }
        event.widthHz=std::max(event.widthHz,width);
        ++event.hits;
        event.observed+=f.sampleEnd-std::max(event.last,f.sampleStart);
        event.last=f.sampleEnd;
    }
}
} // namespace sdrx
