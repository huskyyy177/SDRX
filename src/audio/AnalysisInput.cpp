// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/AnalysisInput.h"
#include "audio/AudioDeviceIdentity.h"
#include <QNetworkDatagram>
#include <QUdpSocket>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace sdrx {
namespace {
using Kind=AnalysisInputOptions::Kind;
using Pair=AnalysisInputOptions::Pair;
struct Context {
    ma_context context{};
    bool initialized=false;
    explicit Context(bool wasapi) {
#ifdef _WIN32
        const ma_backend driver=ma_backend_wasapi;
        initialized=ma_context_init(wasapi ? &driver : nullptr,wasapi ? 1 : 0,nullptr,&context)==MA_SUCCESS;
#else
        if (wasapi) throw std::runtime_error("WASAPI requires Windows");
        initialized=ma_context_init(nullptr,0,nullptr,&context)==MA_SUCCESS;
#endif
        if (!initialized) throw std::runtime_error("Cannot open audio system");
    }
    ~Context(){if (initialized) ma_context_uninit(&context);}
    std::span<ma_device_info> list(bool playback) {
        ma_device_info *inputs=nullptr,*outputs=nullptr;
        ma_uint32 numInputs=0,numOutputs=0;
        if (ma_context_get_devices(&context,&outputs,&numOutputs,&inputs,&numInputs)!=MA_SUCCESS) return {};
        if (playback) return {outputs,numOutputs};
        return {inputs,numInputs};
    }
};
}
struct AnalysisInput::Impl {
    AnalysisInputOptions config;
    std::shared_ptr<audio::AudioStream> sink;
    std::unique_ptr<Context> context;
    ma_decoder decoder{};
    ma_device device{};
    bool fileOpen=false,deviceOpen=false,started=false;
    unsigned sampleRate=0,channelCount=0;
    ma_uint64 length=0;
    std::atomic<std::uint64_t> cursor{0};
    std::atomic_bool eof{false};
    std::mutex mutex;
    std::string failure;
    std::jthread thread;
    ~Impl() {
        stop();
        if (deviceOpen) ma_device_uninit(&device);
        if (fileOpen) ma_decoder_uninit(&decoder);
    }
    void init() {
        if (config.kind==Kind::File) {
            auto fmt=ma_decoder_config_init(ma_format_f32,0,0);
#ifdef _WIN32
            const auto status=ma_decoder_init_file_w(config.file.c_str(),&fmt,&decoder);
#else
            const auto status=ma_decoder_init_file(config.file.c_str(),&fmt,&decoder);
#endif
            if (status!=MA_SUCCESS) throw std::runtime_error("Cannot decode WAV or FLAC input");
            fileOpen=true;
            sampleRate=decoder.outputSampleRate;
            channelCount=decoder.outputChannels;
            if (ma_decoder_get_length_in_pcm_frames(&decoder,&length)!=MA_SUCCESS || !length)
                throw std::runtime_error("Missing audio frames");
        } else if (config.kind==Kind::Capture || config.kind==Kind::Loopback) {
            const bool loopback=config.kind==Kind::Loopback;
            context=std::make_unique<Context>(loopback || config.exclusive);
            auto cfg=ma_device_config_init(loopback ? ma_device_type_loopback : ma_device_type_capture);
            ma_device_id id{};
            if (!config.device.empty()) {
                for (auto& info:context->list(loopback)) {
                    if (audioEndpointKey(context->context.backend,info.id)==config.device) {
                        id=info.id;cfg.capture.pDeviceID=&id;break;
                    }
                }
                if (!cfg.capture.pDeviceID) throw std::runtime_error("Selected audio device is unavailable");
            }
            cfg.capture.format=ma_format_f32;
            cfg.capture.channels=0;
            cfg.capture.shareMode=config.exclusive && !loopback ? ma_share_mode_exclusive : ma_share_mode_shared;
            // Request the endpoint clock. In exclusive mode accept only the
            // explicitly selected native format, never silently resample.
            cfg.sampleRate=config.exclusive && !loopback ? config.rate : 0;
            cfg.dataCallback=&Impl::capture;
            cfg.pUserData=this;
            if (ma_device_init(&context->context,&cfg,&device)!=MA_SUCCESS)
                throw std::runtime_error("Cannot open the selected input format");
            deviceOpen=true;
            sampleRate=device.sampleRate;
            channelCount=device.capture.channels;
            if (device.capture.internalSampleRate!=sampleRate)
                throw std::runtime_error("Audio backend cannot expose the requested native clock");
        } else if (config.kind==Kind::Udp) {
            if (!config.port || config.port>65535) throw std::runtime_error("Invalid UDP port");
            sampleRate=config.rate;
            channelCount=2;
        } else throw std::runtime_error("Unsupported external input");
        if (sampleRate<8000 || sampleRate>192000 || !channelCount || channelCount>32)
            throw std::runtime_error("Expected 8–192 kHz, 1–32 channels");
        if (channelCount==1 && config.right==1) config.right=0;
        if (config.left>=channelCount || config.right>=channelCount ||
            (config.pair==Pair::RightVsLeft && config.left==config.right))
            throw std::runtime_error("Invalid audio channel pair");
    }

    void deliver(const float* source,std::size_t frames,audio::Boundary gap=audio::Boundary::None) {
        const auto to=sink->subscription();
        if (!to) return;
        if (config.pair==Pair::Stereo && channelCount==2 && config.left==0 && config.right==1) {
            sink->publish(to,{source,2*frames},{},0,gap);
            return;
        }
        std::array<float,512> signal,reference;
        while (frames) {
            const auto n=std::min<std::size_t>(frames,signal.size()/2);
            for (std::size_t i=0;i<n;++i) {
                const auto left=source[i*channelCount+config.left];
                const auto right=source[i*channelCount+config.right];
                const bool split=config.pair==Pair::RightVsLeft;
                signal[2*i]=left;
                signal[2*i+1]=right;
                reference[2*i]=left;
                reference[2*i+1]=split ? left : right;
            }
            sink->publish(to,{signal.data(),2*n},{reference.data(),2*n},0,gap);
            gap=audio::Boundary::None;
            frames-=n;
            source+=n*channelCount;
        }
    }
    static void capture(ma_device* device,void*,const void* input,ma_uint32 frames) {
        auto& self=*static_cast<Impl*>(device->pUserData);
        if (input) self.deliver(static_cast<const float*>(input),frames);
        else self.sink->interrupt(self.sink->subscription(),audio::Boundary::SourceGap);
    }
    void failed(const char* reason) {
        std::lock_guard lock(mutex);
        failure=reason;
        eof=true;
    }
    void fileLoop(std::stop_token stop) {
        using Clock=std::chrono::steady_clock;
        auto next=Clock::now();
        const auto count=std::min(1024u,sampleRate/100);
        std::vector<float> pcm(std::size_t(count)*channelCount);
        while (!stop.stop_requested()) {
            ma_uint64 frames=0;
            const auto rc=ma_decoder_read_pcm_frames(&decoder,pcm.data(),count,&frames);
            if (rc!=MA_SUCCESS && rc!=MA_AT_END) {failed("File read failed");return;}
            if (frames) {
                deliver(pcm.data(),std::size_t(frames));
                cursor+=frames;
                next=std::max(Clock::now(),next+std::chrono::duration_cast<Clock::duration>(
                    std::chrono::duration<double>(double(frames)/sampleRate)));
                std::this_thread::sleep_until(next);
            }
            if (!frames || rc==MA_AT_END || cursor>=length) {
                if (!config.loop) {eof=true;return;}
                if (ma_decoder_seek_to_pcm_frame(&decoder,0)!=MA_SUCCESS || !cursor) {
                    failed("Cannot loop this audio file");return;
                }
                sink->interrupt(sink->subscription(),audio::Boundary::SourceGap);
                cursor=0;
            }
        }
    }
    void udpLoop(std::stop_token stop,std::promise<bool> ready) {
        QUdpSocket socket;
        if (!socket.bind(config.allowLan ? QHostAddress::AnyIPv4 : QHostAddress::LocalHost,
                         quint16(config.port),QUdpSocket::DontShareAddress)) {ready.set_value(false);return;}
        ready.set_value(true);
        const int stride=config.pcm16 ? 4 : 8;
        std::vector<float> pcm;
        QHostAddress sender;
        int senderPort=0;
        auto last=std::chrono::steady_clock::now();
        bool hadData=false;
        while (!stop.stop_requested()) {
            if (!socket.hasPendingDatagrams() && !socket.waitForReadyRead(30)) continue;
            const auto datagram=socket.receiveDatagram();
            const auto bytes=datagram.data();
            const auto now=std::chrono::steady_clock::now();
            const bool gap=hadData && (now-last>std::chrono::milliseconds(250) ||
                sender!=datagram.senderAddress() || senderPort!=datagram.senderPort());
            if (bytes.isEmpty() || bytes.size()%stride) {
                sink->interrupt(sink->subscription(),audio::Boundary::SourceGap);
                hadData=false;
                continue;
            }
            sender=datagram.senderAddress();senderPort=datagram.senderPort();last=now;hadData=true;
            pcm.resize(std::size_t(bytes.size()/stride)*2);
            for (std::size_t i=0;i<pcm.size();++i) {
                pcm[i]=config.pcm16 ? qFromLittleEndian<qint16>(bytes.constData()+i*2)/32768.f :
                    std::bit_cast<float>(qFromLittleEndian<quint32>(bytes.constData()+i*4));
            }
            deliver(pcm.data(),pcm.size()/2,gap ? audio::Boundary::SourceGap : audio::Boundary::None);
        }
    }
    void stop() {
        if (started) {ma_device_stop(&device);started=false;}
        thread={};
        sink.reset();
    }
};

AnalysisInput::AnalysisInput(AnalysisInputOptions options):impl_(std::make_unique<Impl>()) {
    impl_->config=std::move(options);
    impl_->init();
}
AnalysisInput::~AnalysisInput()=default;
const AnalysisInputOptions& AnalysisInput::options() const {return impl_->config;}
unsigned AnalysisInput::rate() const {return impl_->sampleRate;}
unsigned AnalysisInput::channels() const {return impl_->channelCount;}
double AnalysisInput::duration() const {return double(impl_->length)/rate();}
double AnalysisInput::position() const {return double(impl_->cursor.load())/rate();}
bool AnalysisInput::ended() const {return impl_->eof;}
std::string AnalysisInput::error() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->failure;
}
std::vector<AnalysisEndpoint> AnalysisInput::devices(bool loopback) {
    std::vector<AnalysisEndpoint> result;
    try {
        Context context(loopback);
        for (auto& info:context.list(loopback))
            result.push_back({audioEndpointKey(context.context.backend,info.id),info.name});
    } catch (const std::exception&) {}
    return result;
}
bool AnalysisInput::seek(double seconds) {
    if (!impl_->fileOpen || impl_->thread.joinable() || !std::isfinite(seconds)) return false;
    const auto frame=std::min(impl_->length-1,ma_uint64(std::llround(std::clamp(seconds,0.,duration())*rate())));
    if (ma_decoder_seek_to_pcm_frame(&impl_->decoder,frame)!=MA_SUCCESS) return false;
    impl_->cursor=frame;
    impl_->eof=false;
    return true;
}
unsigned AnalysisInput::readFile(audio::Packet& packet,unsigned count) {
    if (!impl_->fileOpen || impl_->thread.joinable() || !count || count>audio::Packet::capacity)
        throw std::invalid_argument("Expected a stopped file and one packet or less");
    std::array<float,32*audio::Packet::capacity> pcm;
    ma_uint64 frames=0;
    const auto rc=ma_decoder_read_pcm_frames(&impl_->decoder,pcm.data(),count,&frames);
    if (rc!=MA_SUCCESS && rc!=MA_AT_END) throw std::runtime_error("File read failed");
    packet.token=1;
    packet.first=impl_->cursor;
    packet.frames=unsigned(frames);
    packet.boundary=audio::Boundary::None;
    const auto& c=options();
    for (unsigned i=0;i<packet.frames;++i) {
        const auto left=pcm[i*channels()+c.left],right=pcm[i*channels()+c.right];
        packet.signal[i]={left,right};
        packet.reference[i]={left,c.pair==Pair::RightVsLeft ? left : right};
    }
    impl_->cursor+=frames;
    impl_->eof=rc==MA_AT_END || !frames || impl_->cursor>=impl_->length;
    return packet.frames;
}
void AnalysisInput::start(std::shared_ptr<audio::AudioStream> stream) {
    impl_->stop();
    if (!stream || !stream->subscription()) throw std::runtime_error("No audio analyzer subscription");
    impl_->sink=std::move(stream);
    impl_->failure.clear();
    if (impl_->fileOpen) {
        if (ended() && !seek(0)) throw std::runtime_error("Audio file seek failed");
        impl_->thread=std::jthread([p=impl_.get()](std::stop_token stop){p->fileLoop(stop);});
    } else if (impl_->deviceOpen) {
        if (ma_device_start(&impl_->device)!=MA_SUCCESS) throw std::runtime_error("Audio input failed to start");
        impl_->started=true;
    } else {
        std::promise<bool> ready;
        auto ok=ready.get_future();
        impl_->thread=std::jthread([p=impl_.get(),ready=std::move(ready)](std::stop_token stop) mutable {
            p->udpLoop(stop,std::move(ready));
        });
        if (!ok.get()) throw std::runtime_error("UDP port unavailable");
    }
}
void AnalysisInput::stop() {impl_->stop();}

} // namespace sdrx
