#include "radio/RemoteFrames.h"
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <stdexcept>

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
    repaired+=n; int frames=504/(2*bytes);std::vector<cf32> out(127*frames);
    for(int i=1;i<128;++i){auto* data=shards.at(i).data()+8;auto sample=[&](const std::uint8_t* p){return bytes==2 ? qFromLittleEndian<qint16>(p)/32768.f : float(std::ldexp(double(qFromLittleEndian<qint32>(p)),1-bits));};for(int j=0;j<frames;++j){out[(i-1)*frames+j]={sample(data),sample(data+bytes)};data+=2*bytes;}}
    receive(out,rate,center); return true;
}
void RemoteDecoder::push(std::span<const std::uint8_t> p,const Receive& receive){
    if(p.size()!=512 || (p[3]!=2 && p[3]!=4))return;
    int seq=qFromLittleEndian<quint16>(p.data()); if(next_<0)next_=seq;
    int ahead=(seq-next_+65536)%65536; if(ahead>=32768)return;
    if(ahead>2){int skip=ahead-2;lost+=skip;next_=(next_+skip)&65535;std::erase_if(groups_,[&](auto& it){return ((it.first-next_+65536)%65536)>2;});}
    auto& dst=groups_[seq].shards; if(!dst.contains(p[2]))std::copy(p.begin(),p.end(),dst[p[2]].begin());
    for(;;){auto it=groups_.find(next_);if(it==groups_.end() || it->second.shards.size()<128)break;
        if(!decode(it->second,receive))++lost;groups_.erase(it);next_=(next_+1)&65535;
    }
}
}
