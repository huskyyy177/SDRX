#pragma once
#include "dsp/Resampler.h"
#include "core/Types.h"
#include <array>
#include <bit>
#include <functional>
#include <deque>
#include <optional>
#include <span>

namespace sdrx::radio {
struct VoiceGrant { unsigned group=0; double hz=0; };
struct GrantBatch {
    std::uint64_t latest=0,missed=0;
    std::deque<VoiceGrant> events;
};
class GrantQueue {
public:
    static constexpr std::size_t capacity=64;
    void push(VoiceGrant grant) {
        if (grants_.size()==capacity) grants_.pop_front();
        grants_.push_back(grant);++sequence_;
    }
    // Preserve the sequence across discontinuities so an old cursor cannot
    // suppress new calls and discarded unread grants are accounted for.
    void clear() {grants_.clear();}
    std::uint64_t sequence() const {return sequence_;}
    GrantBatch after(std::uint64_t cursor) const {
        GrantBatch result;
        result.latest=sequence_;
        const auto requested=sequence_>=cursor ? sequence_-cursor : sequence_;
        const auto count=std::min<std::uint64_t>(requested,grants_.size());
        result.missed=requested-count;
        result.events.insert(result.events.end(),grants_.end()-count,grants_.end());
        return result;
    }
private:
    std::uint64_t sequence_=0;
    std::deque<VoiceGrant> grants_;
};
// FDMA C4FM TSDU. Keep the interleaver in dibit-pair coordinates: four
// columns of 13,12,12,12 nibbles, followed by the trellis flush symbol.
class P25Control {
    using Block=std::array<uint8_t,12>;
    struct Plan { double base=0, step=0; };
    struct Lane { uint64_t sync=0; int air=-1, data=0, blocks=0; unsigned nid=0; std::array<unsigned,98> symbols{}; };
    std::array<Lane,4> lanes_{}; std::array<Plan,16> plans_{}; unsigned nac_=~0u;
    RationalResampler resample_; cf32 prev_{}; double rate_; unsigned phase_=0;
    std::array<float,4> history_{}; std::vector<float> fm_,sampled_;
    static std::optional<Block> decode(const std::array<unsigned,98>& in) {
        static constexpr unsigned words[4][4]={{2,12,1,15},{14,0,13,3},{9,7,10,4},{5,11,6,8}};
        std::array<std::array<unsigned,4>,49> back; std::array<int,4> dist{0,999,999,999};
        for(unsigned j=0;j<49;++j) {
            const auto idx=(j/4)+(j%4 ? 1+(j%4)*12 : 0);
            const auto v=(in[2*idx]<<2)|in[2*idx+1]; std::array<int,4> next{999,999,999,999};
            for(unsigned s=0;s<4;++s) for(unsigned d=0;d<4;++d) {
                const int cost=dist[s]+std::popcount(v^words[s][d]);
                if(cost<next[d]) {next[d]=cost;back[j][d]=s;}
            } dist=next;
        }
        Block b{}; unsigned state=0;
        for(int j=48;j>=0;--j) { if(j<48) b[j/4]|=uint8_t(state<<(6-2*(j%4))); state=back[j][state]; }
        uint16_t crc=0;
        for(int j=0;j<10;++j) {crc^=uint16_t(b[j])<<8;for(int k=0;k<8;++k) crc=uint16_t((crc<<1)^((crc&0x8000)?0x1021:0));}
        if(uint16_t(~crc)!=uint16_t(b[10]*256+b[11])) return {}; return b;
    }
public:
    explicit P25Control(double rate):resample_(rate,19200),rate_(rate) {}
    std::optional<VoiceGrant> accept(const Block& b,unsigned nac) {
        if(b[1]!=0 || (b[0]&0x40)) return {};
        if(nac_!=nac) {nac_=nac;plans_={};}
        const unsigned op=b[0]&63;
        if(op==0x34 || op==0x3d) {
            const uint32_t base=(uint32_t(b[6])<<24)|(uint32_t(b[7])<<16)|(uint32_t(b[8])<<8)|b[9];
            plans_[b[2]>>4]={base*5.,double(((b[4]&3)*256+b[5])*125)}; return {};
        }
        if((op!=0 && op!=3) || (b[2]&0x40)) return {}; // No encrypted service, TDMA or manufacturer-specific grants.
        const auto channel=op==0 ? b[3]*256+b[4] : b[4]*256+b[5];
        const unsigned group=op==0 ? b[5]*256+b[6] : b[8]*256+b[9]; const auto p=plans_[channel>>12];
        const auto hz=p.base+(channel&4095)*p.step;
        if(!group || !p.base || !p.step || !validReceiveFrequency(hz)) return {}; return VoiceGrant{group,hz};
    }
    template<class Sink> void feed(std::span<const cf32> iq,Sink&& sink) {
        fm_.resize(iq.size()); for(size_t n=0;n<iq.size();++n){fm_[n]=float(std::arg(iq[n]*std::conj(prev_))*rate_/kTwoPi);prev_=iq[n];}
        resample_.process(fm_.data(),fm_.size(),sampled_);
        for(float x:sampled_) {
            auto slot=phase_++%4; history_[slot]=x; float f=0;for(auto v:history_) f+=v*.25f;
            const unsigned d=f>1200?1:f>=0?0:f> -1200?2:3; auto& lane=lanes_[slot];
            lane.sync=((lane.sync<<2)|d)&0xffffffffffffULL;
            if(std::popcount(lane.sync^0x5575f5ff77ffULL)<=2) {lane.air=24;lane.data=24;lane.blocks=0;lane.nid=0;continue;}
            if(lane.air<0 || lane.air++%36==35) continue;
            const int pos=lane.data++;
            if(pos<32) {lane.nid=(lane.nid<<2)|d; if(pos==31 && (lane.nid&15)!=7) lane.air=-1;}
            if(pos<56) continue;
            auto index=(pos-56)%98; lane.symbols[index]=d;
            if(index==97) {
                auto b=decode(lane.symbols);
                if (b) { if(auto g=accept(*b,lane.nid>>4)) sink(*g); }
                if(++lane.blocks==3 || (b && ((*b)[0]&128))) lane.air=-1;
            }
        }
    }
};
}
