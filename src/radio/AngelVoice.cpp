#include "radio/AngelVoice.h"
#include "radio/CodecLibrary.h"
#include "../../third_party/angel61-wire/WbVoice.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace sdrx::radio {
namespace {
constexpr int frameSymbols=768, samplesPerSymbol=5, coded=2656, information=1584, messageEnd=information-12;
constexpr int frameSamples=frameSymbols*samplesPerSymbol;
constexpr unsigned profile=0x24;
constexpr std::uint64_t headerMask=0x5b3a9c1ef0d2ULL;
struct OpusApi {
    CodecLibrary lib{"sdrx_opus"};
    void* (*encoder)(int,int,int,int*){};
    void* (*decoder)(int,int,int*){};
    int (*control)(void*,int,...){};
    int (*encode)(void*,const float*,int,unsigned char*,int){};
    int (*decode)(void*,const unsigned char*,int,float*,int,int){};
    void (*freeEncoder)(void*){}, (*freeDecoder)(void*){};
    bool ready=lib.symbol(encoder,"opus_encoder_create") && lib.symbol(decoder,"opus_decoder_create") &&
        lib.symbol(control,"opus_encoder_ctl") && lib.symbol(encode,"opus_encode_float") && lib.symbol(decode,"opus_decode_float") &&
        lib.symbol(freeEncoder,"opus_encoder_destroy") && lib.symbol(freeDecoder,"opus_decoder_destroy");
};
OpusApi& api() {static OpusApi instance;return instance;}
const auto& rrc() {
    static const auto coefficients=[] {
        std::array<float,121> a{};double energy=0;
        constexpr double beta=.2;
        for (int i=0;i<121;++i) {
            const double t=(i-60)/5.;
            const double numerator=std::sin(kPi*t*(1-beta))+4*beta*t*std::cos(kPi*t*(1+beta));
            const double h=t==0 ? 1+beta*(4/kPi-1) : numerator/(kPi*t*(1-16*beta*beta*t*t));
            a[i]=float(h);energy+=h*h;
        }
        for(auto& value:a) value/=float(std::sqrt(energy));
        return a;
    }();return coefficients;
}
cf32 qpsk(int bits) {return {bits&2 ? -.70710678f : .70710678f,bits&1 ? -.70710678f : .70710678f};}
unsigned crc(unsigned reg, int width, unsigned polynomial, unsigned value,int bits) {
    const unsigned mask=(1U<<width)-1;
    while(bits--) {
        const bool feedback=((reg>>(width-1))^(value>>bits))&1U;
        reg=((reg<<1)&mask)^(feedback ? polynomial : 0);
    }
    return reg;
}
unsigned golay(unsigned value) {
    unsigned remainder=value<<11;
    for(int i=22;i>=11;--i) if(remainder&(1U<<i)) remainder^=0xc75U<<(i-11);
    const auto word=(value<<11)|remainder;
    return word<<1 | (std::popcount(word)&1);
}
int nearestGolay(unsigned word) {
    int best=4,result=-1;
    static const auto words=[] {std::array<unsigned,4096> a{};for(unsigned i=0;i<a.size();++i)a[i]=golay(i);return a;}();
    for(int i=0;i<4096;++i) {
        int distance=std::popcount(word^words[i]);
        if(distance<best){best=distance;result=i;if(!distance)break;}
    }
    return result;
}
struct Scrambler {
    unsigned reg;
    explicit Scrambler(unsigned count) : reg((count<<9)|511) {}
    int next(){int b=(reg>>14)&1;reg=((reg<<1)|((reg>>13^reg>>14)&1))&32767;return b;}
};
using Bits=std::array<uint8_t,coded>;
unsigned checksum(unsigned header,const Bits& block) {
    unsigned result=crc(4095,12,0x80f,header,16);
    for(int i=0;i<messageEnd;++i) result=crc(result,12,0x80f,block[i],1);
    return result;
}
// Expand the QC parity-check graph once. Both the encoder and the iterative
// receiver work from the same on-air check equations.
using Row=std::vector<int>;
const auto& graph() {
    static const auto rows=[] {
        std::array<Row,coded-information> g;
        for(unsigned edge:angel_wire::checks) {
            unsigned shift=edge%16, col=edge/16%166, row=edge/(16*166);
            for(unsigned t=0;t<16;++t) g[row*16+t].push_back(col*16+(shift+t)%16);
        }
        return g;
    }(); return rows;
}
void parity(Bits& bits) {
    std::array<uint8_t,coded-information> sums{};
    for(size_t i=0;i<sums.size();++i) for(auto index:graph()[i]) if(index<information) sums[i]^=bits[index];
    for(int t=0;t<16;++t) {
        uint8_t first=0;
        for(int i=t;i<int(sums.size());i+=16) first^=sums[i];
        uint8_t p=bits[information+t]=first;
        for(int group=0;group<66;++group) {
            p^=sums[16*group+t];if(group==33) p^=first;
            bits[information+16*(group+1)+t]=p;
        }
    }
}
bool repair(std::array<float,coded>& llr,Bits& bits) {
    const auto& rows=graph();
    std::vector<float> messages(angel_wire::checks.size()*16);
    for(int iteration=0;iteration<12;++iteration) {
        bool good=true;
        for(int i=0;i<coded;++i) bits[i]=llr[i]<0;
        for(const auto& row:rows) {
            int check=0;for(int j:row)check^=bits[j];
            if(check){good=false;break;}
        }
        if(good)return true;
        size_t offset=0;
        for(const auto& row:rows) {
            float minimum=1e6f,second=1e6f;int lowest=-1;bool sign=false;
            for(int j:row){
                float v=llr[j]-messages[offset++];sign^=v<0;
                if(auto a=std::abs(v);a<minimum) {second=minimum;minimum=a;lowest=j;} else second=std::min(second,a);
            }
            offset-=row.size();
            for(int j:row){
                float extrinsic=llr[j]-messages[offset];
                float reply=.80f*(j==lowest ? second : minimum)*((sign!=(extrinsic<0)) ? -1 : 1);
                llr[j]=extrinsic+reply;messages[offset++]=reply;
            }
        }
    }
    return false;
}
}
bool AngelVoice::available(){return api().ready;}
AngelVoice::AngelVoice(bool tx,double rate) : transmit_(tx),real_(rate,48000),imag_(rate,48000) {
    int error=0;
    if(!available())throw std::runtime_error("缺少 Opus 语音库");
    opus_=tx ? api().encoder(48000,1,2049,&error) : api().decoder(48000,1,&error);
    if(!opus_ || error)throw std::runtime_error("无法创建 Opus 编解码器");
    if(tx && (api().control(opus_,4002,18400) || api().control(opus_,4006,0) || api().control(opus_,4040,5007))) {
        api().freeEncoder(opus_);opus_=nullptr;throw std::runtime_error("Opus 不支持 80 ms 帧");
    }
}
AngelVoice::~AngelVoice(){if(transmit_)api().freeEncoder(opus_);else api().freeDecoder(opus_);}
cf32 AngelVoice::pulse(cf32 x) {
    history_[head_]=x; cf32 total{};size_t j=head_;
    for(auto tap:rrc()){total+=history_[j]*tap;j=j ? j-1 : history_.size()-1;}
    head_=(head_+1)%history_.size();return total;
}
void AngelVoice::encode(const std::function<float()>& source,std::vector<cf32>& iq) {
    std::array<float,3840> audio;
    std::generate(audio.begin(),audio.end(),source);
    std::array<uint8_t,184> payload{};
    if(api().encode(opus_,audio.data(),3840,payload.data(),184)!=184) throw std::runtime_error("Angel61 Opus 帧长度错误");
    const unsigned head=profile<<9 | counter_<<3 | 3;
    unsigned info=head<<8 | crc(255,8,7,head,16);
    std::array<unsigned,2> words{golay(info>>12),golay(info&4095)};
    Bits block{},bits{};
    for(unsigned i=0;i<payload.size()*8;++i) block[i]=(payload[i/8]>>(7-i%8))&1;
    unsigned check=checksum(head,block);
    for(int i=0;i<12;++i) block[messageEnd+i]=(check>>(11-i))&1;
    parity(block);Scrambler pn(counter_);
    for(int i=0;i<coded;++i) bits[angel_wire::permutation[i]]=block[i]^pn.next();
    counter_=(counter_+1)%64;
    iq.clear();iq.reserve(frameSamples);int offset=0;
    for(auto role:angel_wire::symbols){
        cf32 symbol;
        if(role<4) symbol=qpsk(role);
        else if(role!=255) {
            int index=role-4, shift=23-index;
            unsigned dibit=(((words[0]>>shift)&1)<<1)|((words[1]>>shift)&1);
            symbol=qpsk(dibit ^ int((headerMask>>(2*shift))&3));
        } else {
            const auto axis=[&](int index){return (bits[index] ? -1.f : 1.f)*(bits[index+2] ? 1.f : 3.f)*.31622777f;};
            symbol={axis(offset),axis(offset+1)};offset+=4;
        }
        for(int i=0;i<5;++i) iq.push_back(pulse(i ? cf32{} : symbol));
    }
}
bool AngelVoice::decode(std::span<const cf32> base,double slope,std::vector<float>& speech) {
    std::array<cf32,frameSymbols> symbols;
    auto phase=cf32{1,0};auto spin=std::polar(1.f,float(-slope));
    std::vector<std::pair<int,cf32>> pilots;
    for(int i=0;i<frameSymbols;++i) {
        symbols[i]=base[i*5]*phase;phase*=spin;
        if(angel_wire::symbols[i]<4) pilots.emplace_back(i,symbols[i]*std::conj(qpsk(angel_wire::symbols[i])));
    }
    // Interpolate the complex channel estimate between neighbouring known symbols.
    size_t segment=0;std::array<cf32,24> header{};std::array<float,coded> txLlr{},received{};int payload=0;
    for(int i=0;i<frameSymbols;++i) {
        while(segment+1<pilots.size() && pilots[segment+1].first<=i) ++segment;
        const auto [begin,gain]=pilots[segment];auto estimate=gain;
        if(segment+1<pilots.size()) {const auto [end,next]=pilots[segment+1];estimate+=(next-gain)*(float(i-begin)/(end-begin));}
        if(std::norm(estimate)<1e-10f)return false;
        auto z=symbols[i]/estimate;auto role=angel_wire::symbols[i];
        if(role>=4 && role!=255) header[role-4]+=z;
        else if(role==255) {
            txLlr[payload++]=z.real();txLlr[payload++]=z.imag();
            txLlr[payload++]=std::abs(z.real())-.63245553f;txLlr[payload++]=std::abs(z.imag())-.63245553f;
        }
    }
    unsigned a=0,b=0;
    for(int i=0;i<24;++i){
        int mask=int(headerMask>>(46-2*i))&3;
        a=(a<<1)|((header[i].real()<0)^(mask>>1));b=(b<<1)|((header[i].imag()<0)^(mask&1));
    }
    const int upper=nearestGolay(a),lower=nearestGolay(b);if(upper<0 || lower<0)return false;
    const unsigned info=(upper<<12)|lower, head=info>>8;
    if((head>>9)!=profile || crc(255,8,7,head,16)!=(info&255)) return false;
    Scrambler pn((head>>3)&63);
    for(int i=0;i<coded;++i) received[i]=txLlr[angel_wire::permutation[i]]*(pn.next() ? -1.f : 1.f);
    Bits block{};if(!repair(received,block))return false;
    unsigned checksumBits=0;for(int i=messageEnd;i<information;++i) checksumBits=checksumBits<<1|block[i];
    if(checksumBits!=checksum(head,block))return false;
    std::array<uint8_t,184> packet{};
    for(size_t i=0;i<packet.size()*8;++i) packet[i/8]|=block[i]<<(7-i%8);
    std::array<float,3840> audio;
    const int count=api().decode(opus_,packet.data(),int(packet.size()),audio.data(),3840,0);
    if (count<0) return false; // A corrupt Opus packet does not invalidate the decoder.
    if (checkedOutput(count,audio.size())!=audio.size() ||
        !std::all_of(audio.begin(),audio.end(),[](float x){return std::isfinite(x);})) return false;
    speech.insert(speech.end(),audio.begin(),audio.end());return true;
}
unsigned AngelVoice::receive(std::span<const cf32> iq,std::vector<float>& speech) {
    inI_.resize(iq.size());inQ_.resize(iq.size());
    for(size_t i=0;i<iq.size();++i){inI_[i]=iq[i].real();inQ_[i]=iq[i].imag();}
    real_.process(inI_.data(),inI_.size(),outI_);imag_.process(inQ_.data(),inQ_.size(),outQ_);
    for(size_t i=0;i<outI_.size();++i)matched_.push_back(pulse({outI_[i],outQ_[i]}));
    speech.clear();size_t at=0;unsigned frames=0;
    while(at+frameSamples+4<=matched_.size()) {
        float best=.77f;int offset=-1;double slope=0;
        for(int k=0;k<5;++k){
            std::array<cf32,16> pilot;cf32 delta{},sum{};float energy=0;
            for(int i=0;i<16;++i){pilot[i]=matched_[at+k+5*i]*std::conj(qpsk(angel_wire::symbols[i]));energy+=std::norm(pilot[i]);if(i)delta+=pilot[i]*std::conj(pilot[i-1]);}
            if(energy<1e-9f)continue;
            auto angle=std::arg(delta);auto step=std::polar(1.f,-angle);cf32 rotation{1,0};
            for(auto point:pilot){sum+=point*rotation;rotation*=step;}
            float score=std::norm(sum)/(16*energy);if(score>best){best=score;offset=k;slope=angle;}
        }
        if(offset>=0 && decode(std::span(matched_).subspan(at+offset),slope,speech)){at+=offset+frameSamples-2;++frames;}else at+=5;
    }
    matched_.erase(matched_.begin(),matched_.begin()+at);return frames;
}
}
