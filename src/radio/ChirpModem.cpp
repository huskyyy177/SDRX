#include "radio/ChirpModem.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
namespace {
int parity(unsigned x) { return std::popcount(x)&1; }
std::uint8_t headerCheck(int length,int cr) {
    const unsigned bits=unsigned(length<<4)|unsigned(cr*2+1);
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
unsigned codeword(unsigned n,int cr) {
    if (cr==1) return n | (parity(n)<<4);
    const unsigned full=n | (parity(n&7)<<4) | (parity(n&14)<<5) | (parity(n&11)<<6) | (parity(n&13)<<7);
    return full&((1u<<(4+cr))-1);
}
using Symbols=std::vector<std::uint16_t>;
void interleave(const Bytes& nibbles,size_t first,bool header,Symbols& symbols,ChirpSettings options) {
    const int rows=header?options.sf-2:options.rows(), cr=header?4:options.cr, columns=4+cr;
    for (int c=0;c<columns;++c) {
        unsigned gray=0;
        for (int r=0;r<rows;++r) {
            const auto idx=first+(r+c)%rows;
            const auto word=codeword(idx<nibbles.size()?nibbles[idx]:15,cr);
            gray|=((word>>c)&1)<<r;
        }
        unsigned binary=gray;
        for (auto shift=gray>>1;shift;shift>>=1) binary^=shift;
        symbols.push_back(std::uint16_t(((binary<<(options.sf-rows))+1)%options.chips()));
    }
}
bool unpack(std::span<const std::uint16_t> symbols,bool header,Bytes& nibbles,ChirpSettings options) {
    const int rows=header?options.sf-2:options.rows(),cr=header?4:options.cr;
    unsigned words[12]{};
    for (unsigned c=0;c<symbols.size();++c) {
        const unsigned bin=((symbols[c]+options.chips()-1)%options.chips())>>(options.sf-rows), gray=bin^(bin>>1);
        for (int r=0;r<rows;++r) words[(r+c)%rows]|=((gray>>r)&1)<<c;
    }
    for (int r=0;r<rows;++r) {
        unsigned best=0,errors=9;
        for (unsigned n=0;n<16;++n) {
            const unsigned d=std::popcount(words[r]^codeword(n,cr));
            if (d<errors) { best=n; errors=d; }
        }
        if (errors>(cr>=3?1u:0u)) return false;
        nibbles.push_back(std::uint8_t(best));
    }
    return true;
}
cf32 chirp(double chip,int symbol,bool down,int chips) {
    double t=chip+symbol;
    if (t>=chips) t-=chips;
    const double cycles=.5*(t*(t/chips-1)-symbol*(double(symbol)/chips-1));
    return std::polar(1.f,float((down?-kTwoPi:kTwoPi)*cycles));
}
}
int ChirpSettings::chips() const {
    if (!valid()) throw std::invalid_argument("Invalid LoRa SF, bandwidth or CR");
    return 1<<sf;
}
Bytes chirpSymbols(std::span<const std::uint8_t> payload) {
    const auto syms=chirpSymbols(payload,{});
    return Bytes(syms.begin(),syms.end());
}
Symbols chirpSymbols(std::span<const std::uint8_t> payload,ChirpSettings options) {
    options.chips();
    if (payload.empty() || payload.size()>255) throw std::invalid_argument("LoRa 支持 1–255 字节载荷");
    const auto len=std::uint8_t(payload.size()), checksum=headerCheck(len,options.cr);
    Bytes nibbles{std::uint8_t(len>>4),std::uint8_t(len&15),std::uint8_t(2*options.cr+1),std::uint8_t(checksum>>4),std::uint8_t(checksum&15)};
    auto append=[&](unsigned byte){nibbles.push_back(byte&15);nibbles.push_back((byte>>4)&15);};
    std::uint8_t mask=255;
    for (auto value:payload) { append(value^mask); mask=maskNext(mask); }
    const unsigned crc=payloadCheck(payload); append(crc); append(crc>>8);
    Symbols symbols; interleave(nibbles,0,true,symbols,options);
    for (size_t i=options.sf-2;i<nibbles.size();i+=options.rows()) interleave(nibbles,i,false,symbols,options);
    return symbols;
}
ChirpWriter::ChirpWriter(std::string_view text,double rate,ChirpSettings options)
    : symbols_(chirpSymbols({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()},options)),
      chips(options.chips()),step_(options.bandwidth/rate) {
    if (!(rate>=options.bandwidth && std::isfinite(rate))) throw std::invalid_argument("LoRa sample rate");
}
cf32 ChirpWriter::next() {
    const double t=chip_;
    const double start=12.25*chips, end=start+symbols_.size()*chips;
    chip_+=step_;
    if (chip_>=end+5*chips) chip_-=end+5*chips;
    if (t>=end) return {};
    if (t>=start) return chirp(std::fmod(t-start,chips),symbols_[size_t((t-start)/chips)],false,chips);
    const int symbol=int(t/chips);
    return chirp(std::fmod(t,chips),symbol==8?24:symbol==9?32:0,symbol>=10,chips);
}
ChirpReader::ChirpReader(double rate,ChirpSettings options)
    : options_(options),chips(options.chips()),fft_(chips),reference_(chips),work_(chips),stride_(rate/options.bandwidth) {
    if (!(rate>=options.bandwidth && std::isfinite(rate))) throw std::invalid_argument("LoRa sample rate");
    for (int i=0;i<chips;++i) reference_[i]=chirp(i,0,false,chips);
}
ChirpReader::Peak ChirpReader::peak(size_t offset,bool down) {
    for (int i=0;i<chips;++i) work_[i]=buffer_[2*(offset+i)+phase_]*(down?reference_[i]:std::conj(reference_[i]));
    fft_.forward(work_.data());
    double sum=0,largest=0; int bin=0;
    for (int i=0;i<chips;++i) { const double power=std::norm(work_[i]);sum+=power;if(power>largest){bin=i;largest=power;} }
    return {bin,largest/std::max(sum,1e-20)};
}
size_t ChirpReader::inspect(const Report& report) {
    // Scan in symbol-sized windows. A repeated up-chirp peak estimates the
    // timing offset. Down-chirps then separate residual CFO from timing error.
    const auto available=buffer_.size()/2;
    if (available<std::max(needed_,size_t(3*chips))) return 0;
    needed_=0;
    // Carrier offset biases an up-chirp and a down-chirp differently.
    // Try both half-chip phases and publish at most one CRC-valid frame.
    const auto before=rejected_;
    phase_=0;
    const auto a=inspectPhase(report);
    if (a>size_t(chips) && rejected_==before) return a;
    const auto needA=needed_;
    const bool badA=rejected_!=before;
    needed_=0;rejected_=before;
    phase_=1;
    const auto b=inspectPhase(report);
    if (b>size_t(chips) && rejected_==before) return b;
    if (!a || !b) {
        if (needA && (!needed_ || needA<needed_)) needed_=needA;
        rejected_=before;
        return 0;
    }
    if (badA) rejected_=before+1;
    return std::max(a,b);
}
size_t ChirpReader::inspectPhase(const Report& report) {
    const auto available=buffer_.size()/2;
    const auto first=peak(0,false);
    if (first.concentration<.13) return chips;
    auto second=peak(chips,false);
    if (second.concentration<.13 || std::abs(distance(first.bin-second.bin))>1) return chips;
    const size_t aligned=wrapBin(-first.bin);
    for (size_t at=aligned;at<aligned+12*chips;at+=chips) {
        if (at+chips>available) return 0;
        auto sync=peak(at,false);
        if (sync.concentration<.12) return chips;
        if (std::abs(distance(sync.bin))<=2) continue;
        if (std::abs(distance(sync.bin-24))>2) return chips;
        if (at+4*chips>available) return 0;
        auto id=peak(at+chips,false), sfd=peak(at+3*chips,true);
        if (std::abs(distance(id.bin-32))>2 || sfd.concentration<.15) return chips;
        const int timing=int(std::lround(double(distance(sfd.bin)-distance(sync.bin-24))/2));
        const int cfo=timing+distance(sync.bin-24);
        const size_t data=size_t(std::ptrdiff_t(at+4*chips+chips/4)+timing);
        if (data+8*chips>available) return 0;
        auto block=[&](size_t pos,int count,bool header,Bytes& nibbles){
            Symbols symbols; for (int i=0;i<count;++i) symbols.push_back(std::uint16_t(wrapBin(peak(pos+i*chips,false).bin-cfo)));
            return unpack(symbols,header,nibbles,options_);
        };
        Bytes header;
        if (!block(data,8,true,header) || header[2]!=options_.cr*2+1) {++rejected_;return data+8*chips;}
        const unsigned len=header[0]*16+header[1];
        if (!len || headerCheck(len,options_.cr)!=header[3]*16+header[4]) {++rejected_;return data+8*chips;}
        const auto rows=options_.rows(),columns=options_.cr+4;
        const auto remaining=std::max(0,(int(len)+2)*2-(options_.sf-7));
        const int blocks=(remaining+rows-1)/rows;
        const size_t end=data+(8+columns*blocks)*chips;
        if (end>available) {needed_=end;return 0;}
        Bytes nibbles(header.begin()+5,header.end()), payload;
        std::uint8_t mask=255;
        for (int b=0;b<blocks;++b)
            if (!block(data+(8+columns*b)*chips,columns,false,nibbles)) {++rejected_;return end;}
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
        } else ++rejected_;
        return end;
    }
    return chips;
}
void ChirpReader::feed(std::span<const cf32> iq,const Report& report) {
    for (auto s:iq) {
        if (!initialized_) { previous_=s; initialized_=true; }
        // Keep two candidate chip phases. nextSample is measured from the
        // preceding input point and starts on the right endpoint.
        while (nextSample_<=1.) {
            buffer_.push_back(previous_+(s-previous_)*float(nextSample_)); nextSample_+=stride_*.5;
        }
        nextSample_-=1.; previous_=s;
    }
    size_t consumed;
    while ((consumed=inspect(report))!=0) buffer_.erase(buffer_.begin(),buffer_.begin()+2*consumed);
}
}
