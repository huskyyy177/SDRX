#include "radio/ChirpModem.h"
#include "radio/AisBurst.h"
#include "radio/AnalogTelevision.h"
#include "radio/DvbTransport.h"
#include "radio/Terrestrial.h"
#include "radio/BroadcastReceiver.h"
#include "radio/Transmit.h"
#include "radio/PaddleKeyer.h"
#include "radio/RadioInput.h"
#include <QHostAddress>
#include <thread>
#include "radio/Packet.h"
#include "radio/FreeDv.h"
#include "radio/M17Modem.h"
#include "radio/AngelVoice.h"
#include "core/SampleSource.h"
#include "audio/AudioDeviceIdentity.h"
#include "core/SpscRingBuffer.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
namespace {
struct TxCaptureContext {
    ma_context context{};
    ma_device_id id{};
    const bool initialized=ma_context_init(nullptr,0,nullptr,&context)==MA_SUCCESS;
    ~TxCaptureContext() { if (initialized) ma_context_uninit(&context); }
    std::string selectDefault() {
        ma_device_info* devices=nullptr;
        ma_uint32 count=0;
        if (initialized && ma_context_get_devices(&context,nullptr,nullptr,&devices,&count)==MA_SUCCESS)
            for (ma_uint32 i=0;i<count;++i) if (devices[i].isDefault) {
                id=devices[i].id;
                return audioEndpointKey(context.backend,id);
            }
        return {};
    }
};
}
std::string defaultTxMicrophoneKey() {
    TxCaptureContext capture;
    return capture.selectDefault();
}
namespace {
Bytes morse(std::string_view text) {
    static constexpr std::string_view codes[] = {".-","-...","-.-.","-..",".","..-.","--.","....","..",".---","-.-",".-..","--","-.","---",".--.","--.-",".-.","...","-","..-","...-",".--","-..-","-.--","--..","-----",".----","..---","...--","....-",".....","-....","--...","---..","----."};
    Bytes out;
    for (unsigned char c : text) {
        if (c==' ') { out.insert(out.end(),4,0); continue; }
        c=static_cast<unsigned char>(std::toupper(c));
        int index=c>='A' && c<='Z' ? c-'A' : c>='0' && c<='9' ? 26+c-'0' : -1;
        if (index<0) throw std::invalid_argument("CW 电文支持字母、数字与空格");
        for (char dot : codes[index]) { out.insert(out.end(),dot=='.'?1:3,1); out.push_back(0); }
        out.insert(out.end(),2,0);
    }
    out.insert(out.end(),7,0); return out;
}
// 2.4 GHz PHY: the low nibble of each octet is sent first, chips c0..c31.
Bytes chips15(std::string_view psduHex) {
    Bytes mpdu; int nibble=-1;
    for (char c : psduHex) {
        if (c==' ') continue;
        int n=c>='0' && c<='9' ? c-'0' : std::toupper(static_cast<unsigned char>(c))-'A'+10;
        if (!std::isxdigit(static_cast<unsigned char>(c))) throw std::invalid_argument("802.15.4 MAC 帧需输入十六进制");
        if (nibble<0) nibble=n; else { mpdu.push_back(std::uint8_t(nibble*16+n)); nibble=-1; }
    }
    if (nibble>=0 || mpdu.empty() || mpdu.size()>125) throw std::invalid_argument("MAC 帧应为 1–125 个完整字节，FCS 自动追加");
    unsigned crc=0;
    for (auto octet : mpdu) { crc^=octet; for (int b=0;b<8;++b) crc=(crc>>1)^((crc&1)?0x8408:0); }
    Bytes octets{0,0,0,0,0xa7,std::uint8_t(mpdu.size()+2)};
    octets.insert(octets.end(),mpdu.begin(),mpdu.end()); octets.push_back(crc&255); octets.push_back(crc>>8);
    Bytes out;
    for (auto b : octets) for (unsigned v : {unsigned(b&15),unsigned(b>>4)}) {
        auto sequence=std::rotr(v<8 ? 0xd9c3522eu : 0x8c96077bu,4*int(v%8));
        for (int i=31;i>=0;--i) out.push_back((sequence>>i)&1);
    }
    return out;
}
class Microphone {
    std::unique_ptr<TxCaptureContext> pinned_;
    ma_device device_{};
    SpscRingBuffer<float> ring_{8192};
    std::array<float,256> block_{};
    std::size_t cursor_=0, size_=0;
    const std::atomic<bool>* cancel_;
    TxMixer::Clock::time_point deadline_;
public:
    Microphone(const std::atomic<bool>* cancel,TxMixer::Clock::time_point deadline,const std::string& expected) : cancel_(cancel),deadline_(deadline) {
        auto config=ma_device_config_init(ma_device_type_capture);
        config.capture.channels=1; config.capture.format=ma_format_f32; config.sampleRate=48000;
        config.pUserData=this;
        config.dataCallback=[](ma_device* device,void*,const void* in,ma_uint32 count) {
            if (in) static_cast<Microphone*>(device->pUserData)->ring_.write(static_cast<const float*>(in),count);
        };
        // Explicit selection prevents a default-device change from silently
        // rerouting an already authorized stream to a different microphone.
        if (!expected.empty()) {
            pinned_=std::make_unique<TxCaptureContext>();
            if (pinned_->selectDefault()!=expected) throw std::runtime_error("默认麦克风已变更，请重新授权");
            config.capture.pDeviceID=&pinned_->id;
        }
        if (ma_device_init(pinned_ ? &pinned_->context : nullptr,&config,&device_)!=MA_SUCCESS)
            throw std::runtime_error("无法打开系统默认麦克风");
        if (!expected.empty() && audioEndpointKey(device_.pContext->backend,device_.capture.id)!=expected) {
            ma_device_uninit(&device_);
            throw std::runtime_error("默认麦克风已变更，请重新授权");
        }
        if (ma_device_start(&device_)!=MA_SUCCESS) { ma_device_uninit(&device_); throw std::runtime_error("麦克风启动失败"); }
    }
    ~Microphone() { ma_device_uninit(&device_); }
    float next() {
        if (cursor_==size_) {
            const auto until=std::min(deadline_,TxMixer::Clock::now()+std::chrono::seconds(1));
            while (!(size_=ring_.read(block_.data(),block_.size()))) {
                if ((cancel_ && cancel_->load()) || TxMixer::Clock::now()>=until) throw std::runtime_error("麦克风采集已停止或超时");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            cursor_=0;
        }
        const float v=block_[cursor_++]; return std::isfinite(v) ? std::clamp(v,-1.f,1.f) : 0.f;
    }
};
struct AudioFile {
    ma_decoder decoder{};
    std::array<float,1024> block{}; std::size_t pos=0,available=0;
    explicit AudioFile(const std::filesystem::path& path,int rate=48000) {
        auto config=ma_decoder_config_init(ma_format_f32,1,rate);
#ifdef _WIN32
        auto result=ma_decoder_init_file_w(path.c_str(),&config,&decoder);
#else
        auto result=ma_decoder_init_file(path.c_str(),&config,&decoder);
#endif
        if (result!=MA_SUCCESS) throw std::runtime_error("无法打开音频输入文件");
    }
    ~AudioFile() { ma_decoder_uninit(&decoder); }
    float next() {
        if (pos==available) {
            ma_uint64 n=0; auto result=ma_decoder_read_pcm_frames(&decoder,block.data(),block.size(),&n);
            if (!n && (result==MA_AT_END || result==MA_SUCCESS)) {
                if (ma_decoder_seek_to_pcm_frame(&decoder,0)!=MA_SUCCESS) throw std::runtime_error("无法循环音频文件");
                result=ma_decoder_read_pcm_frames(&decoder,block.data(),block.size(),&n);
            }
            if (!n || (result!=MA_SUCCESS && result!=MA_AT_END)) throw std::runtime_error("读取音频输入失败");
            pos=0; available=std::size_t(n);
        }
        float value=block[pos++]; return std::isfinite(value)?std::clamp(value,-1.f,1.f):0.f;
    }
};
}
struct TxMixer::Voice {
    TxChannel c; double rate, symbolPhase=0,symbolRate=0,audioPhase=0,fmPhase=0,readPhase=1;
    std::complex<double> carrier{1,0},step;
    cf32 last{},next{}; std::size_t index=0, histIndex=0;
    Bytes symbols; std::unique_ptr<AudioFile> audio; std::unique_ptr<RawIqSource> file;
    std::array<float,127> history{}, hilbert{};
    std::vector<cf32> cache;
    std::unique_ptr<Microphone> mic;
    std::uint64_t dwellSamples=0, samplesLeft=0;
    double sweepFrequency=0;
    bool sweepFinished=false;
    PaddleKeyer keyer;
    unsigned unitSamples=0;
    double envelope=0;
    std::unique_ptr<RadioInput> network;
    const std::atomic<bool>* cancel;
    const Clock::time_point deadline;
    double streamCenter=0;
    std::unique_ptr<M17Modem> m17;
    std::unique_ptr<ChirpWriter> lora;
    std::unique_ptr<AisBurst> ais;
    std::unique_ptr<AtvWriter> atv;
    std::unique_ptr<DrmWriter> drm;
    std::unique_ptr<DvbModulator> dvbs;
    std::unique_ptr<BroadcastProgram> program;
    std::unique_ptr<FreeDv> dv;
    std::unique_ptr<AngelVoice> angel;
    std::vector<cf32> dvFrame; std::size_t dvPos=0;
    Voice(const TxChannel& config,int r,const std::atomic<bool>* stop,Clock::time_point limit) : c(config), rate(r),cancel(stop),deadline(limit),step(std::polar(1.,kTwoPi*c.offset/r)) {
        if (!std::isfinite(c.offset) || !std::isfinite(c.tone) || !std::isfinite(c.deviation) || c.tone<=0 || c.tone>16000 || c.deviation<=0 || c.deviation>100000)
            throw std::invalid_argument("无效的调制参数");
        double width=c.tone;
        bool analog=c.mode<=TxMode::Dsb;
        if (c.mode==TxMode::DvbT || c.mode==TxMode::DvbT2) {
            const bool t2 = c.mode==TxMode::DvbT2;
            if (!terrestrialWidth(t2, c.tvWidthKhz) || r<=1000*c.tvWidthKhz)
                throw std::invalid_argument("请使用大于电视频道带宽的输出采样率");
            program=std::make_unique<BroadcastProgram>(t2, c.tvWidthKhz, r, c.input);
            width=500.*c.tvWidthKhz;
        }
        if (c.mode==TxMode::DabEnsemble) {
            if (r<2000000) throw std::invalid_argument("DAB 输出至少需要 2 MSa/s");
            program=std::make_unique<BroadcastProgram>(r, c.input);
            width=790000.;
        }
        if (c.mode==TxMode::DvbS || c.mode==TxMode::DvbS2) {
            if (c.symbolRate<32000 || c.symbolRate>2000000 || r<2*c.symbolRate)
                throw std::invalid_argument("卫星电视支持 32 k–2 MBd，输出采样率至少为符号率的两倍");
            dvbs=std::make_unique<DvbModulator>(c.input,c.symbolRate,r,c.mode==TxMode::DvbS2);
            width=.7*c.symbolRate;
        }
        if (c.mode==TxMode::Drm) { drm=std::make_unique<DrmWriter>(c.input,c.tone,c.text,r); width=5000; }
        if (c.mode==TxMode::Ais) { ais=std::make_unique<AisBurst>(c.source,c.dac,c.function,c.text,r); width=10000; }
        if (c.mode==TxMode::Lora) { lora=std::make_unique<ChirpWriter>(c.text,r); width=62500; }
        if (c.mode==TxMode::Angel61) {
            if (r<48000) throw std::invalid_argument("Angel61 输出采样率至少为 48 kSa/s");
            angel=std::make_unique<AngelVoice>(true,48000);width=6250.;
            if (!c.input.empty()) audio=std::make_unique<AudioFile>(c.input,48000);
        }
        if (c.mode==TxMode::M17) {m17=std::make_unique<M17Modem>(0,c.source,c.destination);width=6250;if(!c.input.empty())audio=std::make_unique<AudioFile>(c.input,8000);}
        if (c.mode==TxMode::Dv1600 || c.mode==TxMode::Dv700) {
            dv=std::make_unique<FreeDv>(c.mode==TxMode::Dv1600?0:7,0); width=3200;
            if (!c.input.empty()) audio=std::make_unique<AudioFile>(c.input,dv->speechRate());
        }
        if (c.microphone && !analog) throw std::invalid_argument("麦克风输入需要模拟话音模式");
        if (analog && (c.microphone || !c.input.empty())) {
            if (c.microphone) mic=std::make_unique<Microphone>(stop,limit,c.microphoneKey);
            else audio=std::make_unique<AudioFile>(c.input);
            width=16000;
            for (int i=0;i<127;++i) {
                int lag=i-63;
                if (lag%2) hilbert[i]=float(2/(kPi*lag)*(.54-.46*std::cos(kTwoPi*i/126)));
            }
        }
        if (c.mode==TxMode::Nfm || c.mode==TxMode::Wfm) width+=c.deviation;
        if (c.mode==TxMode::Atv625 || c.mode==TxMode::Atv525) {
            if (r<2000000) throw std::invalid_argument("ATV 亮度信道需要至少 2 MSa/s");
            width=.375*r;
            atv=std::make_unique<AtvWriter>(c.mode==TxMode::Atv625,r,c.picture);
        }
        if (c.mode==TxMode::Carrier) width=0;
        if (c.mode==TxMode::Rtty) {
            if (!(c.baud>=30 && c.baud<=300) || !(c.shift>=50 && c.shift<=1000)) throw std::invalid_argument("RTTY 参数超出范围");
            symbols=rttySymbols(c.text); symbolRate=c.baud; width=c.shift*.5+c.baud;
        }
        if (c.mode==TxMode::Sweep) {
            if (!std::isfinite(c.sweepEnd) || !std::isfinite(c.sweepStep) || !(c.sweepStep>0) ||
                c.dwellMs<10 || c.dwellMs>10000 || std::abs(c.sweepEnd)>=rate*.5 || std::abs(c.sweepEnd-c.offset)/c.sweepStep>4095)
                throw std::invalid_argument("扫频参数无效：请检查通带、步长与驻留时间");
            width=0; sweepFrequency=c.offset; dwellSamples=samplesLeft=std::uint64_t(std::llround(rate*c.dwellMs/1000.));
        }
        if (c.mode==TxMode::Cw) { if (c.paddle) {
                if (c.paddleWpm<5 || c.paddleWpm>60) throw std::invalid_argument("电键速度范围为 5 至 60 WPM");
                unitSamples=unsigned(std::lround(1.2*rate/c.paddleWpm));
            } else if (!c.straightKey) symbols=morse(c.text); symbolRate=16.6666667; width=200; }
        if (c.mode==TxMode::Packet) { symbols=packetSymbols(c.source,c.destination,c.text); symbolRate=1200; width=2200+c.deviation; }
        if (c.mode==TxMode::Dot15) { symbols=chips15(c.text); symbolRate=2e6; width=1.5e6; if (r<4000000) throw std::invalid_argument("802.15.4 需要至少 4 MSa/s"); }
        if (c.mode==TxMode::UdpInput || c.mode==TxMode::RemoteInput) {
            if (c.offset!=0 || QHostAddress(QString::fromStdString(c.bindAddress)).isNull())
                throw std::invalid_argument("网络基带需要本机监听地址、匹配的采样率和零频偏");
            const bool remote = c.mode==TxMode::RemoteInput;
            network=std::make_unique<RadioInput>(remote ? Input::Remote : Input::Udp,InputSettings{c.bindAddress,c.listenPort,r},0,false);
            std::string error;
            if (!network->start(&error)) throw std::runtime_error(error);
            width=0;
        }
        if (c.mode==TxMode::IqFile) {
            RawIqSettings settings; std::string error;
            if (!readSdrIqHeader(c.input,settings,error)) throw std::invalid_argument(error);
            if (settings.sampleRate!=rate || c.offset!=0) throw std::invalid_argument("I/Q 回放需要与文件相同的输出采样率和零频偏");
            file=std::make_unique<RawIqSource>(c.input,settings,true,false);
            if (!file->isOpen()) throw std::runtime_error(file->error());
            width=0;
        }
        if (std::abs(c.offset)+width>=rate*.5) throw std::invalid_argument("通道超出基带窗口，请提高采样率或降低频偏");
    }
    cf32 analytic() {
        if (!audio && !mic) { auto z=std::polar(1.f,float(audioPhase)); audioPhase=std::remainder(audioPhase+kTwoPi*c.tone/rate,kTwoPi); return z; }
        while (readPhase>=1) {
            history[histIndex]=mic ? mic->next() : audio->next(); float q=0;
            for (int i=0;i<127;i+=2) q+=hilbert[i]*history[(histIndex+127-i)%127];
            last=next; next={history[(histIndex+64)%127],q}; histIndex=(histIndex+1)%127; readPhase-=1;
        }
        auto z=last+float(readPhase)*(next-last); readPhase+=48000/rate; return z;
    }
    void mix(std::span<cf32> out, float gain) {
        if (network) {
            cache.resize(out.size());
            const auto limit=std::min(deadline, Clock::now() + (streamCenter ? std::chrono::milliseconds(300) : std::chrono::milliseconds(2500)));
            size_t done=0;
            while (done<out.size()) {
                if (cancel && cancel->load()) throw std::runtime_error("网络基带输出已取消");
                if (Clock::now()>=limit) throw std::runtime_error("网络基带输入超时，已停止输出");
                if (network->streamSampleRate()!=rate) throw std::runtime_error("远端采样率与输出不匹配");
                const auto got=network->read(cache.data()+done,cache.size()-done);
                if (got<0) throw std::runtime_error(network->lastError());
                if (!got) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
                if (network->lastReadGap().value_or(SampleGap{}))
                    throw std::runtime_error("网络基带输入不连续，已停止输出");
                const double center=c.mode==TxMode::RemoteInput ? network->lastReadCenterFrequency() : 1.;
                if (streamCenter && streamCenter!=center) throw std::runtime_error("远端中心频率已改变，已停止输出");
                streamCenter=center; done+=size_t(got);
            }
            for (size_t i=0;i<out.size();++i) {
                const double level=std::hypot(double(cache[i].real()),double(cache[i].imag()));
                out[i]+=cache[i]*float(gain/std::max(1.,level));
            }
            return;
        }
        if (file) {
            cache.resize(out.size()); std::size_t n=0;
            while (n<cache.size()) { auto got=file->read(cache.data()+n,cache.size()-n); if (got<=0) throw std::runtime_error("读取 I/Q 文件失败"); n+=std::size_t(got); }
            for (std::size_t i=0;i<out.size();++i) out[i]+=cache[i]*gain;
            return;
        }
        for (auto& s : out) {
            cf32 z{1,0}; bool mark=!symbols.empty() && symbols[index];
            if (c.mode==TxMode::Sweep) {
                if (!samplesLeft && !sweepFinished) {
                    if (sweepFrequency==c.sweepEnd) sweepFinished=true;
                    else {
                        sweepFrequency+=std::copysign(std::min(c.sweepStep,std::abs(c.sweepEnd-sweepFrequency)),c.sweepEnd-sweepFrequency);
                        step=std::polar(1.,kTwoPi*sweepFrequency/rate); samplesLeft=dwellSamples;
                    }
                }
                if (sweepFinished) z={}; else --samplesLeft;
            } else if (program) z=program->next();
            else if (dvbs) z=dvbs->next();
            else if (drm) z=drm->next();
            else if (ais) z=ais->next();
            else if (lora) z=lora->next();
            else if (dv || m17 || angel) {
                if (readPhase>=1) {
                    if (dvPos==dvFrame.size()) {
                        auto sample=[this]{if(audio)return audio->next(); audioPhase=std::remainder(audioPhase+kTwoPi*c.tone/(angel ? 48000 : m17 ? 8000 : dv->speechRate()),kTwoPi); return float(.6*std::sin(audioPhase));};
                        if(angel)angel->encode(sample,dvFrame);else if(m17)m17->encode(sample,dvFrame);else dv->encode(sample,dvFrame); dvPos=0;
                    }
                    last=next; next=dvFrame[dvPos++]; readPhase-=1;
                }
                z=last+float(readPhase)*(next-last); readPhase+=(angel ? 48000 : m17 ? 24000 : dv->modemRate())/rate;
            } else if (atv) { z={atv->next(),0};
            } else if (c.mode<=TxMode::Dsb) {
                auto message=analytic();
                switch(c.mode) {
                case TxMode::Am: z={.55f+.45f*message.real(),0}; break;
                case TxMode::Usb: z=message; break;
                case TxMode::Lsb: z=std::conj(message); break;
                case TxMode::Dsb: z={message.real(),0}; break;
                default: fmPhase+=kTwoPi*c.deviation*message.real()/rate; z=std::polar(1.f,float(fmPhase)); break;
                }
            } else if (c.mode==TxMode::Cw) { if (c.paddle) mark=keyer.sample(c.paddle->load(std::memory_order_relaxed),unitSamples);
                else if (c.straightKey) mark=c.straightKey->load(std::memory_order_relaxed);
                envelope+=std::clamp(double(mark)-envelope,-250./rate,250./rate); z={float(envelope),0}; }
            else if (c.mode==TxMode::Rtty) { fmPhase+=kPi*(mark?c.shift:-c.shift)/rate; z=std::polar(1.f,float(fmPhase)); }
            else if (c.mode==TxMode::Packet) {
                audioPhase=std::remainder(audioPhase+kTwoPi*(mark?1200:2200)/rate,kTwoPi);
                fmPhase+=kTwoPi*c.deviation*std::sin(audioPhase)/rate; z=std::polar(1.f,float(fmPhase));
            } else if (c.mode==TxMode::Dot15) {
                float a=float((mark?1:-1)*std::sin(kPi*.5*symbolPhase));
                bool prev=symbols[(index+symbols.size()-1)%symbols.size()]!=0;
                float b=float((prev?1:-1)*std::cos(kPi*.5*symbolPhase));
                z=index%2 ? cf32(b,a) : cf32(a,b);
            }
            fmPhase=std::remainder(fmPhase,kTwoPi);
            if (!symbols.empty() && (symbolPhase+=symbolRate/rate)>=1) { symbolPhase-=1; index=(index+1)%symbols.size(); }
            s+=gain*z*cf32(carrier); carrier*=step;
        }
        carrier/=std::abs(carrier);
    }
};
TxMixer::TxMixer(std::span<const TxChannel> channels,int rate,const std::atomic<bool>* cancel,Clock::time_point deadline) {
    if (channels.empty() || channels.size()>16 || rate<24000 || rate>12000000) throw std::invalid_argument("需要 1–16 个发射通道和 24 k–12 MSa/s 的采样率");
    for (auto& c : channels) voices_.push_back(std::make_unique<Voice>(c,rate,cancel,deadline));
}
TxMixer::~TxMixer()=default;
void TxMixer::read(std::span<cf32> out) {
    std::fill(out.begin(),out.end(),cf32{});
    float gain=.85f/static_cast<float>(voices_.size());
    for (auto& voice : voices_) voice->mix(out,gain);
}
} // namespace sdrx::radio
