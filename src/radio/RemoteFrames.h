#pragma once
#include "core/Types.h"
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
    std::uint64_t lost=0, repaired=0;
private:
    struct Group { std::map<unsigned,Datagram> shards; };
    bool decode(Group& group,const Receive& receive);
    std::map<int,Group> groups_; int next_=-1;
};
}
