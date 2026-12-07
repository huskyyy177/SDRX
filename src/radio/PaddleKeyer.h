#pragma once
#include <cstdint>
namespace sdrx::radio {
// CTS = dit, DSR = dah. Elements have one silent unit between them. Squeezing
// both contacts alternates elements, with the opposite contact latched during a mark.
class PaddleKeyer {
public:
    bool sample(unsigned contacts, unsigned unitSamples) {
        if (remaining_==0) {
            if (mark_) { mark_=false; remaining_=unitSamples; }
            else {
                const auto request=contacts|latched_;
                if (!request) return false;
                last_=request==3 ? (last_==1 ? 2 : 1) : request;
                mark_=true; remaining_=unitSamples*(last_==2 ? 3u : 1u); latched_=0;
            }
        }
        if (mark_) latched_|=contacts & (3u ^ last_);
        --remaining_; return mark_;
    }
private:
    unsigned last_=2, remaining_=0, latched_=0;
    bool mark_=false;
};
}
