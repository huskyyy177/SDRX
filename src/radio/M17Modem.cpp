#include "radio/M17Modem.h"
#include "radio/CodecLibrary.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace sdrx::radio {
namespace {
struct Api {
    CodecLibrary modem{"sdrx_dvoice"};
#ifdef _WIN32
    CodecLibrary codec{"libcodec2"};
#else
    CodecLibrary codec{"codec2"};
#endif
    void* (*linkOpen)(const char*,const char*){}; void (*linkClose)(void*){};
    void (*symbols)(void*,const std::uint8_t*,int,float*){};
    int (*frame)(void*,int,const float*,std::uint8_t*,char*){};
    void* (*open)(int){}; void (*close)(void*){};void (*encode)(void*,unsigned char*,short*){};void (*decode)(void*,short*,const unsigned char*){};
    int (*frameSamples)(void*){},(*frameBits)(void*){};
    bool ready=codec.symbol(frameSamples,"codec2_samples_per_frame") && codec.symbol(frameBits,"codec2_bits_per_frame") &&
        modem.symbol(linkOpen,"sdrx_m17_open")&&modem.symbol(linkClose,"sdrx_m17_close")&&modem.symbol(symbols,"sdrx_m17_symbols")&&modem.symbol(frame,"sdrx_m17_frame")&&codec.symbol(open,"codec2_create")&&codec.symbol(close,"codec2_destroy")&&codec.symbol(encode,"codec2_encode")&&codec.symbol(decode,"codec2_decode");
};
Api& api(){static Api a;return a;}
std::array<double,41> pulse(){
    std::array<double,41> out{};
    for(int i=0;i<41;++i){double t=(i-20)/5.; if(t==0)out[i]=.5+2/kPi;
        else out[i]=(std::sin(kPi*t*.5)+2*t*std::cos(kPi*t*1.5))/(kPi*t*(1-4*t*t));}
    return out;
}
const auto rrc=pulse();
int symbol(unsigned dibit){constexpr int map[]{1,3,-1,-3};return map[dibit&3];}
}
bool M17Modem::available(){return api().ready;}
M17Modem::M17Modem(double inputRate,const std::string& source,const std::string& destination):rate_(inputRate){
    if(inputRate>0){rateConv_=std::make_unique<RationalResampler>(inputRate,24000);speechConv_=std::make_unique<RationalResampler>(8000,48000);}
    if(!available() || !(link_=api().linkOpen(source.c_str(),destination.c_str())))throw std::invalid_argument("M17 编解码器或呼号不可用");
    codec_=api().open(0);
    if (!codec_ || api().frameSamples(codec_)!=160 || api().frameBits(codec_)!=64) {
        if (codec_) api().close(codec_);
        api().linkClose(link_);
        throw std::runtime_error("Codec2 3200 模式不可用");
    }
}
M17Modem::~M17Modem(){api().close(codec_);api().linkClose(link_);}
double M17Modem::filter(double x){history_[head_]=x;double v=0;unsigned p=head_;for(double tap:rrc){v+=tap*history_[p];p=p?p-1:40;}if(++head_==41)head_=0;return v;}
void M17Modem::encode(const std::function<float()>& speech,std::vector<cf32>& iq){
    std::array<float,192> symbols;std::array<std::uint8_t,16> bits{};
    if(frame_>=0)for(int part=0;part<2;++part){std::array<short,160> pcm;for(auto& s:pcm)s=short(std::clamp(speech(),-1.f,1.f)*30000);api().encode(codec_,bits.data()+8*part,pcm.data());}
    api().symbols(link_,bits.data(),frame_,symbols.data());if(++frame_>=32768)frame_=0;
    iq.clear();iq.reserve(960);for(auto value:symbols)for(int i=0;i<5;++i){double v=filter(i?0:value);fmPhase_=std::remainder(fmPhase_+kTwoPi*800/24000*v,kTwoPi);iq.push_back(std::polar(1.f,float(fmPhase_)));}
}
unsigned M17Modem::receive(std::span<const cf32> iq,std::vector<float>& speech,std::string& label){
    disc_.resize(iq.size());for(std::size_t i=0;i<iq.size();++i){disc_[i]=float(std::arg(iq[i]*std::conj(previous_))*rate_/(kTwoPi*800));previous_=iq[i];}
    rateConv_->process(disc_.data(),disc_.size(),audio_);for(auto v:audio_)matched_.push_back(float(filter(v)/5));
    std::size_t first=0;unsigned frames=0;speech.clear();
    while(first+965<=matched_.size()){
        auto error=[&](std::size_t offset,unsigned word){double e=0;for(int i=0;i<8;++i){double diff=matched_[offset+5*i]-symbol(word>>(14-2*i));e+=diff*diff;}return e;};
        double best=3.8;int offset=-1;unsigned sync=0;
        for(unsigned word:{0x55f7u,0xff5du}) for(int delta=0;delta<5;++delta){double e=error(first+delta,word);if(e<best){best=e;sync=word;offset=delta;}}
        if(offset<0){first+=5;continue;}first+=offset;
        std::array<float,184> symbols;for(int i=0;i<184;++i)symbols[i]=matched_[first+40+5*i];
        std::array<std::uint8_t,16> bits;char description[64]{};
        int result=api().frame(link_,sync==0x55f7,symbols.data(),bits.data(),description);
        checkedOutput(result,2);
        description[sizeof(description)-1]=0;
        if (*description) label=description;
        if(result==2){decoded_.resize(320);for(int i=0;i<2;++i){std::array<short,160> pcm;api().decode(codec_,pcm.data(),bits.data()+i*8);for(unsigned j=0;j<160;++j)decoded_[160*i+j]=pcm[j]/32768.f;}speechConv_->process(decoded_.data(),decoded_.size(),tmp_);speech.insert(speech.end(),tmp_.begin(),tmp_.end());++frames;}
        first+=result?956:5;
    }
    matched_.erase(matched_.begin(),matched_.begin()+first);return frames;
}
}
