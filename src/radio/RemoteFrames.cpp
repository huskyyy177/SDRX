#include "radio/RemoteFrames.h"
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace sdrx::radio {
namespace {
struct Field {
    std::array<std::uint8_t,512> exp{}; std::array<unsigned,256> log{};
    Field(){unsigned n=1;for(unsigned i=0;i<255;++i){exp[i]=std::uint8_t(n);log[n]=i;n<<=1;if(n&256)n^=0x14d;}for(unsigned i=255;i<512;++i)exp[i]=exp[i-255];}
    std::uint8_t product(unsigned a,unsigned b)const{return a && b ? exp[log[a]+log[b]] : 0;}
    std::uint8_t divide(unsigned a,unsigned b)const{return a ? exp[log[a]+255-log[b]] : 0;}
};
const Field gf;
std::uint8_t coefficient(unsigned row,unsigned col){return gf.divide(128^col,row^col);}
unsigned checksum(std::span<const std::uint8_t> p){unsigned crc=~0u;for(auto v:p){crc^=v;for(int i=0;i<8;++i)crc=(crc>>1)^((crc&1)?0xedb88320u:0u);}return ~crc;}
std::uint64_t senderStamp(const std::uint8_t* meta) {
    if (checksum({meta,26})!=qFromLittleEndian<quint32>(meta+26) || meta[14]!=128 || meta[15]>32) return 0;
    const auto micros=qFromLittleEndian<quint32>(meta+22);
    if (micros>=1000000) return 0;
    return 1000000ULL*qFromLittleEndian<quint32>(meta+18)+micros;
}
void addScaled(std::uint8_t* dst,const std::uint8_t* src,std::uint8_t coeff){
    if(!coeff)return;
    if(coeff==1){for(int i=0;i<504;++i)dst[i]^=src[i];return;}
    for(int i=0;i<504;++i)dst[i]^=gf.product(coeff,src[i]);
}
}
std::vector<Datagram> encodeRemote(std::span<const cf32> iq,std::uint16_t sequence,int rate,double center,unsigned redundancy){
    if(iq.size()>remoteFrameSamples || redundancy>32 || rate<1000 || !validReceiveFrequency(center))throw std::invalid_argument("Remote I/Q 帧参数无效");
    std::vector<Datagram> out(128+redundancy);
    for(unsigned i=0;i<out.size();++i){auto* d=out[i].data();qToLittleEndian<quint16>(sequence,d);d[2]=std::uint8_t(i);d[3]=2;d[4]=16;}
    auto* meta=out[0].data()+8; qToLittleEndian<quint64>(quint64(std::llround(center)),meta);qToLittleEndian<quint32>(rate,meta+8);
    meta[12]=2; meta[13]=16;meta[14]=128;meta[15]=std::uint8_t(redundancy);
    auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    qToLittleEndian<quint32>(quint32(us/1000000),meta+18);qToLittleEndian<quint32>(quint32(us%1000000),meta+22);qToLittleEndian<quint32>(checksum({meta,26}),meta+26);
    for(unsigned i=0;i<iq.size();++i){auto* dst=out[1+i/126].data()+8+4*(i%126);auto scale=[](float v){return qint16(std::clamp(std::lround(v*32768.),-32768L,32767L));};qToLittleEndian(scale(iq[i].real()),dst);qToLittleEndian(scale(iq[i].imag()),dst+2);}
    for(unsigned n=128;n<out.size();++n)for(unsigned j=0;j<128;++j)addScaled(out[n].data()+8,out[j].data()+8,coefficient(n,j));
    return out;
}
bool RemoteDecoder::decode(Group& group,const Receive& receive){
    auto& shards=group.shards; if(shards.size()<128) return false;
    std::vector<unsigned> missing,parity;
    for(unsigned i=0;i<128;++i)if(!shards.contains(i))missing.push_back(i);
    for(auto& [key,d]:shards)if(key>=128 && parity.size()<missing.size())parity.push_back(key);
    unsigned n=unsigned(missing.size()); if(n>32 || n!=parity.size())return false;
    std::vector<std::vector<std::uint8_t>> m(n,std::vector<std::uint8_t>(n)); std::vector<Datagram> work(n);
    for(unsigned row=0;row<n;++row){
        work[row]=shards.at(parity[row]);
        for(auto& [col,data]:shards) if(col<128)addScaled(work[row].data()+8,data.data()+8,coefficient(parity[row],col));
        for(unsigned col=0;col<n;++col)m[row][col]=coefficient(parity[row],missing[col]);
    }
    for(unsigned col=0;col<n;++col){
        unsigned pivot=col;while(pivot<n && !m[pivot][col])++pivot;if(pivot==n)return false;
        std::swap(m[col],m[pivot]);std::swap(work[col],work[pivot]);auto divisor=m[col][col];
        for(auto& v:m[col])v=gf.divide(v,divisor);for(unsigned i=8;i<512;++i)work[col][i]=gf.divide(work[col][i],divisor);
        for(unsigned row=0;row<n;++row)if(row!=col){auto c=m[row][col];for(unsigned j=col;j<n;++j)m[row][j]^=gf.product(c,m[col][j]);addScaled(work[row].data()+8,work[col].data()+8,c);}
    }
    for(unsigned i=0;i<n;++i)shards.emplace(missing[i],work[i]);
    auto* meta=shards.at(0).data()+8;int bytes=meta[12]&15,bits=meta[13];
    if(checksum({meta,26})!=qFromLittleEndian<quint32>(meta+26) || meta[14]!=128 || !((bytes==2 && bits==16)||(bytes==4 && (bits==24 || bits==32))))return false;
    double rate=qFromLittleEndian<quint32>(meta+8),center=double(qFromLittleEndian<quint64>(meta));
    if(rate<1000 || rate>100000000 || !validReceiveFrequency(center)) return false;
    if (meta[15]>32 || std::any_of(parity.begin(),parity.end(),[&](auto key){return key>=128u+meta[15];})) return false;
    const auto stamp=senderStamp(meta);
    if (stamp && stamp<epochStamp_) return false;
    if (stamp) lastStamp_=std::max(lastStamp_,stamp);
    repaired+=n; int frames=504/(2*bytes);std::vector<cf32> out(127*frames);
    if (missing_) {
        const bool known=!ambiguous_ && frameSize_==out.size() && rate_==rate && center_==center;
        if (known) {
            lostSamples+=missing_*out.size();
            pending_.add(Gap::RemoteFrame,missing_*out.size(),missing_);
        } else {
            unknownFrames+=missing_;
            pending_.add(Gap::RemoteFrame,std::nullopt,missing_);
        }
        missing_=0; ambiguous_=false;
    }
    if (center_ && center!=center_) pending_.add(Gap::Retune,0);
    if (rate_ && rate!=rate_) pending_.add(Gap::Rate,0);
    center_=center; rate_=rate; frameSize_=out.size();
    lastGap_=std::exchange(pending_,{});
    for(int i=1;i<128;++i){auto* data=shards.at(i).data()+8;auto sample=[&](const std::uint8_t* p){return bytes==2 ? qFromLittleEndian<qint16>(p)/32768.f : float(std::ldexp(double(qFromLittleEndian<qint32>(p)),1-bits));};for(int j=0;j<frames;++j){out[(i-1)*frames+j]={sample(data),sample(data+bytes)};data+=2*bytes;}}
    receive(out,rate,center); return true;
}
void RemoteDecoder::push(std::span<const std::uint8_t> p,const Receive& receive) {
    if (p.size()!=512 || (p[3]!=2 && p[3]!=4) || p[2]>=160) return;
    const int seq=qFromLittleEndian<quint16>(p.data());
    const auto timestamp=p[2]==0 ? senderStamp(p.data()+8) : 0;
    if (next_<0) next_=seq;
    int ahead=(seq-next_+65536)%65536;
    // Sequence numbers alone cannot distinguish a replay from a new sender.
    // Require newer, checksum-validated metadata to move backwards. A small
    // forward jump through zero is ordinary wrap with missing frames. The
    // two-frame reorder buffer only controls when we commit that loss.
    constexpr int maxForwardWithoutStamp=128;
    if (timestamp && lastStamp_ && timestamp>lastStamp_ &&
        ((seq==0 && ahead>maxForwardWithoutStamp) || (ahead>=32768 && timestamp-lastStamp_>1000000))) {
        groups_.clear(); next_=seq; ahead=0; ++restarts;
        pending_.add(Gap::SenderRestart); frameSize_=0; epochStamp_=timestamp;
    }
    if (ahead>=32768 || (timestamp && timestamp<epochStamp_)) return;
    if (ahead>maxForwardWithoutStamp && (!timestamp || timestamp<=lastStamp_)) return;
    auto advance=[&](bool force) {
        auto it=groups_.find(next_);
        const bool ready=it!=groups_.end() && it->second.shards.size()>=128;
        if (!ready && !force) return false;
        if (!ready || !decode(it->second,receive)) {
            ++lost; ++missing_;
            if (it!=groups_.end() && !it->second.shards.empty() && frameSize_) {
                const auto& header=it->second.shards.begin()->second;
                if (frameSize_!=127*504/(2*header[3])) ambiguous_=true;
            }
        }
        if (it!=groups_.end()) groups_.erase(it);
        next_=(next_+1)&65535;
        return true;
    };
    while (ahead>2) {
        if (groups_.empty()) {
            const auto skip=ahead-2;
            lost+=skip; missing_+=skip; next_=(next_+skip)&65535; break;
        }
        advance(true); --ahead;
    }
    auto& shards=groups_[seq].shards;
    if (auto [it,inserted]=shards.try_emplace(p[2]);inserted)
        std::copy(p.begin(),p.end(),it->second.begin());
    while (advance(false)) {}
}
}
