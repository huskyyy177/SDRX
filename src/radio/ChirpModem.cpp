#include "radio/ChirpModem.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
namespace {
constexpr int chips=128;
constexpr double bandwidth=125000;
int wrapBin(int x) { return (x%chips+chips)%chips; }
int distance(int x) { return wrapBin(x+64)-64; }
int parity(unsigned x) { return std::popcount(x)&1; }
std::uint8_t headerCheck(int length) {
    const unsigned bits=unsigned(length<<4)|3; // CR=1, CRC present
    unsigned out=0;
    for (unsigned mask:{0xf00u,0x8e1u,0x49au,0x257u,0x12fu}) out=(out<<1)|parity(bits&mask);
    return std::uint8_t(out);
}
std::uint16_t payloadCheck(std::span<const std::uint8_t> bytes) {
    std::uint16_t crc=0;
    for (size_t i=0;i+2<bytes.size();++i) {
        crc^=std::uint16_t(bytes[i])<<8;
        for(int bit=0;bit<8;++bit) crc=std::uint16_t((crc<<1)^((crc&0x8000)?0x1021:0));
    }
    if (bytes.size()>1) crc^=std::uint16_t(bytes[bytes.size()-2])<<8;
    return crc^bytes.back();
}
std::uint8_t maskNext(unsigned v) { return std::uint8_t((v<<1)|parity(v&0xb8)); }
unsigned codeword(unsigned n,bool header) {
    if (!header) return n | (parity(n)<<4);
    return n | (parity(n&7)<<4) | (parity(n&14)<<5) | (parity(n&11)<<6) | (parity(n&13)<<7);
}
void interleave(const Bytes& nibbles,size_t first,bool header,Bytes& symbols) {
    const int rows=header?5:7, columns=header?8:5;
    for (int c=0;c<columns;++c) {
        unsigned gray=0;
        for (int r=0;r<rows;++r) {
            const auto idx=first+(r+c)%rows;
            const auto word=codeword(idx<nibbles.size()?nibbles[idx]:15,header);
            gray|=((word>>c)&1)<<r;
        }
        unsigned binary=gray;
        for (auto shift=gray>>1;shift;shift>>=1) binary^=shift;
        symbols.push_back(std::uint8_t((binary*(header?4:1)+1)%chips));
    }
}
bool unpack(std::span<const std::uint8_t> symbols,bool header,Bytes& nibbles) {
    const int rows=header?5:7;
    unsigned words[7]{};
    for (unsigned c=0;c<symbols.size();++c) {
        const unsigned bin=wrapBin(symbols[c]-1)/(header?4:1), gray=bin^(bin>>1);
        for (int r=0;r<rows;++r) words[(r+c)%rows]|=((gray>>r)&1)<<c;
    }
    for (int r=0;r<rows;++r) {
        unsigned best=0,errors=9;
        for (unsigned n=0;n<16;++n) {
            const unsigned d=std::popcount(words[r]^codeword(n,header));
            if (d<errors) { best=n; errors=d; }
        }
        if (errors>(header?1u:0u)) return false;
        nibbles.push_back(std::uint8_t(best));
    }
    return true;
}
cf32 chirp(double chip,int symbol,bool down) {
    double t=chip+symbol;
    if (t>=chips) t-=chips;
    const double cycles=.5*(t*(t/chips-1)-symbol*(double(symbol)/chips-1));
    return std::polar(1.f,float((down?-kTwoPi:kTwoPi)*cycles));
}
}
Bytes chirpSymbols(std::span<const std::uint8_t> payload) {
    if (payload.empty() || payload.size()>255) throw std::invalid_argument("LoRa 支持 1–255 字节载荷");
    const auto len=std::uint8_t(payload.size()), checksum=headerCheck(len);
    Bytes nibbles{std::uint8_t(len>>4),std::uint8_t(len&15),3,std::uint8_t(checksum>>4),std::uint8_t(checksum&15)};
    auto append=[&](unsigned byte){nibbles.push_back(byte&15);nibbles.push_back((byte>>4)&15);};
    std::uint8_t mask=255;
    for (auto value:payload) { append(value^mask); mask=maskNext(mask); }
    const unsigned crc=payloadCheck(payload); append(crc); append(crc>>8);
    Bytes symbols; interleave(nibbles,0,true,symbols);
    for (size_t i=5;i<nibbles.size();i+=7) interleave(nibbles,i,false,symbols);
    return symbols;
}
ChirpWriter::ChirpWriter(std::string_view text,double rate) : symbols_(chirpSymbols({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()})),step_(bandwidth/rate) {}
cf32 ChirpWriter::next() {
    const double t=chip_;
    const double start=12.25*chips, end=start+symbols_.size()*chips;
    chip_+=step_;
    if (chip_>=end+5*chips) chip_-=end+5*chips;
    if (t>=end) return {};
    if (t>=start) return chirp(std::fmod(t-start,chips),symbols_[size_t((t-start)/chips)],false);
    const int symbol=int(t/chips);
    return chirp(std::fmod(t,chips),symbol==8?24:symbol==9?32:0,symbol>=10);
}
ChirpReader::ChirpReader(double rate) : stride_(rate/bandwidth) {
    for (int i=0;i<chips;++i) reference_[i]=chirp(i,0,false);
}
ChirpReader::Peak ChirpReader::peak(size_t offset,bool down) {
    for (int i=0;i<chips;++i) work_[i]=buffer_[offset+i]*(down?reference_[i]:std::conj(reference_[i]));
    fft_.forward(work_.data());
    double sum=0,largest=0; int bin=0;
    for (int i=0;i<chips;++i) { const double power=std::norm(work_[i]);sum+=power;if(power>largest){bin=i;largest=power;} }
    return {bin,largest/std::max(sum,1e-20)};
}
size_t ChirpReader::inspect(const Report& report) {
    // Scan in symbol-sized windows. A repeated up-chirp peak estimates the
    // timing offset. Down-chirps then separate residual CFO from timing error.
    if (buffer_.size()<3*chips) return 0;
    auto first=peak(0,false);
    if (first.concentration<.13) return chips;
    auto second=peak(chips,false);
    if (second.concentration<.13 || std::abs(distance(first.bin-second.bin))>1) return chips;
    const size_t aligned=wrapBin(-first.bin);
    for (size_t at=aligned;at<aligned+12*chips;at+=chips) {
        if (at+chips>buffer_.size()) return 0;
        auto sync=peak(at,false);
        if (sync.concentration<.12) return chips;
        if (std::abs(distance(sync.bin))<=2) continue;
        if (std::abs(distance(sync.bin-24))>2) return chips;
        if (at+4*chips>buffer_.size()) return 0;
        auto id=peak(at+chips,false), sfd=peak(at+3*chips,true);
        if (std::abs(distance(id.bin-32))>2 || sfd.concentration<.15) return chips;
        const int timing=int(std::lround(double(distance(sfd.bin)-distance(sync.bin-24))/2));
        const int cfo=timing+distance(sync.bin-24);
        const size_t data=size_t(std::ptrdiff_t(at+4*chips+chips/4)+timing);
        if (data+8*chips>buffer_.size()) return 0;
        auto block=[&](size_t pos,int count,bool header,Bytes& nibbles){
            Bytes symbols; for (int i=0;i<count;++i) symbols.push_back(std::uint8_t(wrapBin(peak(pos+i*chips,false).bin-cfo)));
            return unpack(symbols,header,nibbles);
        };
        Bytes header;
        if (!block(data,8,true,header) || header[2]!=3) return chips;
        const unsigned len=header[0]*16+header[1];
        if (!len || headerCheck(len)!=header[3]*16+header[4]) return chips;
        const unsigned blocks=((len+2)*2+6)/7;
        const size_t end=data+(8+5*blocks)*chips;
        if (end>buffer_.size()) return 0;
        Bytes nibbles, payload; std::uint8_t mask=255;
        for (unsigned b=0;b<blocks;++b) if (!block(data+(8+5*b)*chips,5,false,nibbles)) return chips;
        for (unsigned i=0;i<len+2;++i) {
            std::uint8_t octet=nibbles[2*i]|(nibbles[2*i+1]<<4);
            if (i<len) { octet^=mask; mask=maskNext(mask); }
            payload.push_back(octet);
        }
        const auto crc=payloadCheck(std::span(payload).first(len));
        if (payload[len]==(crc&255) && payload[len+1]==(crc>>8)) {
            Message m; m.text="LoRa · " + std::to_string(len) + " B · ";
            constexpr char hex[]="0123456789ABCDEF";
            for (unsigned i=0;i<len;++i) {
                if (payload[i]>=32 && payload[i]<127) m.text+=char(payload[i]);
                else {m.text+="\\x";m.text+=hex[payload[i]>>4];m.text+=hex[payload[i]&15];}
            }
            report(std::move(m));
        }
        return end;
    }
    return chips;
}
void ChirpReader::feed(std::span<const cf32> iq,const Report& report) {
    for (auto s:iq) {
        if (!initialized_) { previous_=s; initialized_=true; }
        if (nextSample_<1.) {
            buffer_.push_back(previous_+(s-previous_)*float(nextSample_)); nextSample_+=stride_;
        }
        nextSample_-=1.; previous_=s;
    }
    size_t consumed;
    while ((consumed=inspect(report))!=0) buffer_.erase(buffer_.begin(),buffer_.begin()+consumed);
}
}
