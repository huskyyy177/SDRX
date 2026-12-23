#pragma once
#include "core/SpscRingBuffer.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace sdrx {
// Callback-owned state. Only the final playback copy follows the output clock.
// No allocation, waiting or sharing of phase between playback endpoints.
struct MonitorBuffer {
    static constexpr double limitPpm=500.;
    std::size_t target=0;
    bool primed=false;
    double ppm=0,phase=0,filteredError=0,integral=0;
    std::array<float,2> previous{};
    bool havePrevious=false,fadeIn=false;
    std::uint64_t refills=0;
    void resetClock() {
        phase=ppm=filteredError=integral=0.;
        primed=havePrevious=false;
    }
    bool render(SpscRingBuffer<float>& ring,float* out,std::size_t frames,
                unsigned channels,unsigned rate,int latencyMs) {
        if (!frames) return true;
        if (!rate || !channels || channels>2 || !out) return false;
        const auto count=frames*channels;
        const auto wanted=std::min(ring.capacity()/channels,
            std::max(frames,std::size_t(rate)*std::clamp(latencyMs,20,250)/1000))*channels;
        if (target!=wanted) {
            const auto queued=ring.readAvailable();
            if (wanted<target && queued>wanted) ring.discard(queued-wanted);
            target=wanted;
            resetClock();
        }
        const auto view=ring.readWindow();
        const auto available=view.count/channels;
        if (!primed && view.count<target) {
            std::fill_n(out,count,0.f);
            return true;
        }
        if (primed) {
            // Filter USB batching and scheduler jitter before steering. The
            // integral covers static clock mismatch without a steady fill bias.
            const double dt=double(frames)/rate;
            const double error=(double(available)-double(target/channels))/rate;
            filteredError += std::min(1.,dt/.8)*(std::clamp(error,-.020,.020)-filteredError);
            const double demand=filteredError*110000.+integral;
            if (std::abs(demand)<limitPpm || filteredError*demand<0.)
                integral=std::clamp(integral+3500.*dt*filteredError,-limitPpm,limitPpm);
            ppm+=std::clamp(std::clamp(demand,-limitPpm,limitPpm)-ppm,-dt*60.,dt*60.);
        }
        const double step=1.+ppm*1.e-6;
        double pos=phase;
        std::size_t made=0;
        for (;made<frames && pos<available;++made,pos+=step) {
            const auto i=std::size_t(pos);
            const auto u=float(pos-i);
            for (unsigned c=0;c<channels;++c) {
                const auto read=[&](std::size_t f){return view[f*channels+c];};
                const float a=read(i);
                const float z=i ? read(i-1) : havePrevious ? previous[c]:a;
                const float b=i+1<available ? read(i+1):a;
                const float d=i+2<available ? read(i+2):b;
                // Four-point interpolation keeps both stereo samples on one clock.
                out[made*channels+c]=a+.5f*u*((b-z)+u*((2*z-5*a+4*b-d)+u*(3*(a-b)+d-z)));
            }
        }
        const auto used=std::min(available,std::size_t(pos));
        if (used) {
            for (unsigned c=0;c<channels;++c) previous[c]=view[(used-1)*channels+c];
            havePrevious=true; ring.discard(used*channels);
        }
        phase=pos-used;
        const auto ramp=std::min(made,std::size_t(rate)/333);
        if (fadeIn || made<frames) {
            for (std::size_t i=0;i<ramp;++i) {
                const auto gain=float(i)/ramp;
                for (unsigned c=0;c<channels;++c) {
                    if (fadeIn) out[i*channels+c]*=gain;
                    if (made<frames) out[(made-1-i)*channels+c]*=gain;
                }
            }
        }
        fadeIn=false;
        if (made<frames) {
            ++refills; resetClock(); fadeIn=true;
            std::fill(out+made*channels,out+count,0.f);
            return false;
        }
        primed=true;
        return true;
    }
};
} // namespace sdrx
