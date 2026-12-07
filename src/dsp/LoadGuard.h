#pragma once
#include <algorithm>
namespace sdrx {
// Sampled once per half second. Degrade the display first; neither the
// recording sample rate nor the audio demodulation bandwidth is changed.
struct LoadGuard {
    int level=0, hot=0, cool=0;
    void observe(bool pressure) {
        if (pressure) { cool=0; if (++hot>=2) { level=std::min(2,level+1); hot=0; } }
        else { hot=0; if (++cool>=10) { level=std::max(0,level-1); cool=0; } }
    }
    double fps(double requested) const {
        if (!level) return requested;
        const double cap=level==1 ? 12. : 4.;
        return requested>0 ? std::min(requested,cap) : cap;
    }
};
}
