#pragma once
#include "core/SampleEvents.h"

namespace sdrx {
// IQ only. Control messages on another stream have independent counters.
class IqSequence {
public:
    enum class Format { Spy32,NetSdr16 };
    explicit IqSequence(Format kind):kind_(kind) {}
    struct Result {bool accept=true; SampleGap gap;};
    void reset(){last_.reset();size_=0;restartCandidate_=false;variable_=false;}
    Result next(std::uint32_t sequence,std::size_t size) {
        Result result;
        if (last_) {
            const auto previous=*last_;
            const bool net=kind_==Format::NetSdr16;
            // Some SpyServer implementations leave the counter at zero.
            if (sequence==previous && (net || sequence!=0)) return {false,{}};
            if (net && !sequence) {
                // A delayed zero by itself must not restart a live stream.
                restartCandidate_=true;return {false,{}};
            }
            const auto distance=net ? (sequence>=previous ? sequence-previous : sequence+65535-previous)
                                    : sequence-previous;
            if ((net && restartCandidate_ && sequence==1 && previous!=65535) ||
                (!net && (distance>=0x80000000u || (!sequence && previous!=0xffffffffu && previous!=0)))) {
                result.gap.add(Gap::SenderRestart);
                variable_=false;
            } else {
                restartCandidate_=false;
                if (net && distance>32767) return {false,{}};
                if (size_!=size) variable_=true;
                if (distance>1) {
                    const auto lost=std::uint64_t(distance-1);
                    // Variable packets and SpyServer framing do not promise a
                    // specific sample count for a message that never arrived.
                    if (net && !variable_) result.gap.add(Gap::NetworkPacket,lost*size,lost);
                    else result.gap.add(Gap::NetworkPacket,std::nullopt,lost);
                }
            }
        }
        last_=sequence;size_=size;restartCandidate_=false;return result;
    }
private:
    Format kind_;
    std::optional<std::uint32_t> last_;
    std::size_t size_=0;
    bool restartCandidate_=false,variable_=false;
};
} // namespace sdrx
