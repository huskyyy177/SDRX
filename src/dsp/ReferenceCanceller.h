#pragma once
#include "core/Types.h"
#include <algorithm>
#include <array>
#include <cmath>
namespace sdrx {
// Short complex NLMS for a synchronously sampled interference-reference
// antenna. Reference must favor QRM over the desired station.
class ReferenceCanceller {
    std::array<cf32,8> weights_{},delay_{}; unsigned pos_=0;
public:
    void reset() { weights_={};delay_={};pos_=0; }
    void process(cf32* main,const cf32* reference,size_t count) {
        for(size_t n=0;n<count;++n) {
            delay_[pos_]=reference[n]; cf32 prediction{}; float power=1e-6f;
            for(unsigned k=0;k<8;++k){const auto r=delay_[(pos_-k)&7];prediction+=weights_[k]*r;power+=std::norm(r);}
            auto error=main[n]-prediction;
            for(unsigned k=0;k<8;++k) weights_[k]=weights_[k]*.999999f+(.04f/power)*error*std::conj(delay_[(pos_-k)&7]);
            main[n]=error; pos_=(pos_+1)&7;
        }
    }
};
}
