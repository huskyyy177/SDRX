#pragma once
#include "core/SampleEvents.h"
#include <array>
#include <chrono>
#include <map>
#include <functional>
#include <span>
#include <vector>

namespace sdrx::radio {
// Remote I/Q wire profile: 128 systematic 504-byte shards, metadata in shard 0.
using Datagram=std::array<std::uint8_t,512>;
inline constexpr unsigned remoteFrameSamples=127*126;
using RemoteFrame=std::array<cf32,remoteFrameSamples>;
std::vector<Datagram> encodeRemote(std::span<const cf32> iq,std::uint16_t sequence,int rate,double center,unsigned redundancy);
class RemoteDecoder {
public:
    using Receive=std::function<void(std::span<const cf32>,double,double)>;
    void push(std::span<const std::uint8_t> packet,const Receive& receive);
    std::uint64_t lost=0, repaired=0, lostSamples=0, unknownFrames=0, restarts=0;
    SampleGap lastGap() const {return lastGap_;}
private:
    struct Group { std::map<unsigned,Datagram> shards; };
    bool decode(Group& group,const Receive& receive);
    std::uint64_t lastStamp_=0,epochStamp_=0,missing_=0;
    std::size_t frameSize_=0;
    double rate_=0,center_=0;
    bool ambiguous_=false;
    SampleGap pending_,lastGap_;
    std::map<int,Group> groups_; int next_=-1;
};
}
