#include "radio/Transmit.h"
#include "radio/RemoteFrames.h"
#include <QDateTime>
#include <QHostAddress>
#include <QSaveFile>
#include <QUdpSocket>
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <thread>
#if SDRX_HAS_SOAPY
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Formats.hpp>
#include <SoapySDR/Errors.hpp>
#endif

namespace sdrx::radio {
namespace {
void write(QSaveFile& file,const QByteArray& data) {
    if (file.write(data)!=data.size()) throw std::runtime_error(file.errorString().toStdString());
}
QByteArray iqHeader(const OutputSpec& spec) {
    QByteArray bytes(32,0);
    auto* p=bytes.data();
    qToLittleEndian<quint32>(spec.rate,p); qToLittleEndian<quint64>(quint64(std::llround(spec.frequency)),p+4);
    qToLittleEndian<quint64>(QDateTime::currentMSecsSinceEpoch(),p+12); qToLittleEndian<quint32>(24,p+20);
    quint32 crc=~0u;
    for (int i=0;i<28;++i) {
        crc^=quint8(p[i]); for (int b=0;b<8;++b) crc=(crc>>1)^((crc&1)?0xedb88320u:0u);
    }
    qToLittleEndian<quint32>(~crc,p+28); return bytes;
}
#if SDRX_HAS_SOAPY
struct Hardware {
    SoapySDR::Device* device=nullptr;
    SoapySDR::Stream* stream=nullptr;
    bool active=false;
    bool close() noexcept {
        if (!device) return true;
        bool ok=true;
        try { if (active && device->deactivateStream(stream)!=0) ok=false; } catch (...) { ok=false; }
        try { if (stream) device->closeStream(stream); } catch (...) { ok=false; }
        try { SoapySDR::Device::unmake(device); } catch (...) { ok=false; }
        device=nullptr; stream=nullptr; active=false;
        return ok;
    }
    ~Hardware() { close(); }
    using Clock = std::chrono::steady_clock;
    Clock::time_point deadline;
    void check(const std::atomic<bool>& cancel) const {
        if (cancel.load()) throw std::runtime_error("PTT 已释放");
        if (Clock::now() >= deadline) throw std::runtime_error("PTT 已超时停发");
    }
    void open(const OutputSpec& s, const std::atomic<bool>& cancel, Clock::time_point limit) {
        deadline = limit;
        check(cancel);
        if (s.endpoint.empty()) throw std::invalid_argument("请选择发射设备");
        device=SoapySDR::Device::make(s.endpoint);
        if (!device || device->getNumChannels(SOAPY_SDR_TX)==0) throw std::runtime_error("此设备未提供 TX 信道");
        if (!s.centers.empty()) {
            const auto ranges=device->getFrequencyRange(SOAPY_SDR_TX,0);
            for (double hz:s.centers) if (!validReceiveFrequency(hz) || std::none_of(ranges.begin(),ranges.end(),[&](const auto& r){return hz>=r.minimum() && hz<=r.maximum();}))
                throw std::runtime_error("发射列表含设备范围以外的频率");
        }
        device->setSampleRate(SOAPY_SDR_TX,0,s.rate); device->setFrequency(SOAPY_SDR_TX,0,s.frequency);
        if (!(std::abs(device->getSampleRate(SOAPY_SDR_TX,0)-s.rate)<=.5 && std::abs(device->getFrequency(SOAPY_SDR_TX,0)-s.frequency)<=2))
            throw std::runtime_error("设备无法使用指定的发射采样率或中心频率");
        if (!device->listGains(SOAPY_SDR_TX,0).empty()) {
            const auto gain=device->getGainRange(SOAPY_SDR_TX,0);
            if (!(s.gain>=gain.minimum() && s.gain<=gain.maximum())) throw std::runtime_error("发射增益超出设备范围");
            if (device->hasGainMode(SOAPY_SDR_TX,0)) device->setGainMode(SOAPY_SDR_TX,0,false);
            device->setGain(SOAPY_SDR_TX,0,s.gain);
            if (!(std::abs(device->getGain(SOAPY_SDR_TX,0)-s.gain)<=std::max(.1,gain.step()/2)))
                throw std::runtime_error("设备发射增益读回与请求不符");
        } else if (s.gain!=0) throw std::runtime_error("设备没有可调发射增益");
        check(cancel);
        stream=device->setupStream(SOAPY_SDR_TX,SOAPY_SDR_CF32,{0});
        check(cancel);
        if (!stream) throw std::runtime_error("无法创建硬件发射流");
        active=true; // Also attempt deactivation if the driver fails partway through activation.
        if (device->activateStream(stream)!=0) throw std::runtime_error("启动硬件发射流失败");
        check(cancel);
    }
    void retune(double hz,const std::atomic<bool>& cancel) {
        check(cancel);
        if (device->deactivateStream(stream)!=0) throw std::runtime_error("重调前关闭发射流失败");
        active=false; device->setFrequency(SOAPY_SDR_TX,0,hz);
        if (!(std::abs(device->getFrequency(SOAPY_SDR_TX,0)-hz)<=2)) throw std::runtime_error("发射列表频率读回不符");
        check(cancel); active=true;
        if (device->activateStream(stream)!=0) throw std::runtime_error("重调后启用发射流失败");
    }
    void send(std::span<const cf32> data,const std::atomic<bool>& cancel,bool end) {
        const auto mtu=device->getStreamMTU(stream);
        while (!data.empty()) {
            check(cancel);
            auto count=std::min(data.size(),mtu?mtu:data.size());
            // Partial writes must not signal end-of-burst ahead of the last sample.
            if (end && count==data.size() && count>1) --count;
            const void* buffers[]={data.data()}; int flags=end && data.size()==1 ? SOAPY_SDR_END_BURST : 0;
            const auto remaining=std::chrono::duration_cast<std::chrono::microseconds>(deadline-Clock::now()).count();
            int n=device->writeStream(stream,buffers,count,flags,0,long(std::clamp<std::int64_t>(remaining,1,50000)));
            check(cancel);
            if (n<=0 || std::size_t(n)>count) throw std::runtime_error(std::string("TX: ")+SoapySDR::errToStr(n));
            data=data.subspan(std::size_t(n));
        }
    }
};
#endif
}
void transmit(std::span<const TxChannel> channels,const OutputSpec& s,const std::atomic<bool>& cancel,const std::function<void()>& onKeyed) {
    if (cancel) throw std::runtime_error("输出已停止");
    if (!validReceiveFrequency(s.frequency) || s.seconds<1 || s.seconds>120 || !std::isfinite(s.gain)) throw std::invalid_argument("无效的发射频率、时长或增益");
    if (!s.centers.empty() && (s.type!=Output::Hardware || s.centers.size()>64 || s.centers.front()!=s.frequency || s.centerDwellMs<50 || s.centerDwellMs>10000 ||
        s.centers.size()*s.centerDwellMs>std::size_t(s.seconds)*1000)) throw std::invalid_argument("请检查硬件频点表、驻留和总时限");
    const auto deadline = s.type==Output::Hardware ? TxMixer::Clock::now()+std::chrono::seconds(s.seconds) : TxMixer::Clock::time_point::max();
    TxMixer mixer(channels,s.rate,&cancel,deadline);
    QSaveFile file; QHostAddress host; std::unique_ptr<QUdpSocket> udp;
    if (s.type==Output::Hardware) {
#if SDRX_HAS_SOAPY
        Hardware hardware;
        bool closed=false;
        try {
            // Validate the first block, including live input, before keying the radio.
            std::array<cf32,4096> samples;
            const auto dwellFrames=std::llround(s.rate*s.centerDwellMs/1000.);
            auto segmentRemaining=s.centers.empty() ? std::int64_t(s.rate)*s.seconds : dwellFrames;
            mixer.read(std::span(samples).first(std::min<std::int64_t>(segmentRemaining,samples.size())));
            if (TxMixer::Clock::now()>=deadline) throw std::runtime_error("PTT 已到时限");
            hardware.open(s,cancel,deadline);
            if (onKeyed) onKeyed();
            auto remaining=segmentRemaining*(s.centers.empty() ? 1 : std::int64_t(s.centers.size()));
            std::size_t centerIndex=0;
            bool first=true;
            while (remaining>0) {
                hardware.check(cancel);
                auto data=std::span(samples).first(std::min<std::int64_t>(segmentRemaining,samples.size()));
                if (!first) mixer.read(data);
                first=false; remaining-=data.size();
                segmentRemaining-=data.size();
                hardware.send(data,cancel,segmentRemaining==0);
                if (!segmentRemaining && remaining>0) { hardware.retune(s.centers.at(++centerIndex),cancel); segmentRemaining=dwellFrames; }
            }
            closed=hardware.close();
        } catch (...) {
            if (!hardware.close()) throw std::runtime_error("TX 驱动关闭失败，请检查设备射频状态");
            throw;
        }
        if (!closed) throw std::runtime_error("TX 驱动关闭失败，请检查设备射频状态");
        return;
#else
        throw std::runtime_error("当前构建未启用 SoapySDR");
#endif
    }
    if (s.type==Output::File) {
        file.setFileName(QString::fromStdU16String(s.file.u16string()));
        if (!file.open(QIODevice::WriteOnly)) throw std::runtime_error(file.errorString().toStdString());
        write(file,iqHeader(s));
    } else {
        if (!host.setAddress(QString::fromStdString(s.endpoint)) || s.port<1 || s.port>65535) throw std::invalid_argument("无效的 UDP 地址或端口");
        udp=std::make_unique<QUdpSocket>();
    }
    std::uint16_t sequence=0;
    std::vector<cf32> block(s.type==Output::Remote?remoteFrameSamples:4096); QByteArray bytes;
    using Clock=std::chrono::steady_clock; auto began=Clock::now();
    auto total=std::int64_t(s.rate)*s.seconds;
    const bool paced=udp || std::any_of(channels.begin(),channels.end(),[](const auto& c){ return c.microphone || c.straightKey || c.paddle; });
    for (std::int64_t pos=0;pos<total;) {
        if (cancel.load()) throw std::runtime_error("输出已停止");
        auto data=std::span(block).first(std::size_t(std::min<std::int64_t>(block.size(),total-pos)));
        mixer.read(data);
        if(s.type==Output::Remote) {
            const auto packets=encodeRemote(data,sequence++,s.rate,s.frequency,4);
            for(auto& p:packets) if(udp->writeDatagram(reinterpret_cast<const char*>(p.data()),p.size(),host,quint16(s.port))!=static_cast<qint64>(p.size()))throw std::runtime_error(udp->errorString().toStdString());
        } else {
            bytes.resize(qsizetype(data.size()*8)); char* dst=bytes.data();
            for (auto z : data) for (float v : {z.real(),z.imag()}) {
                if (s.type==Output::File) qToLittleEndian<qint32>(qint32(std::clamp(std::lround(v*8388608.),-8388608L,8388607L)),dst);
                else qToLittleEndian(std::bit_cast<quint32>(v),dst);
                dst+=4;
            }
            if (s.type==Output::File) write(file,bytes);
            else for (qsizetype i=0;i<bytes.size();i+=1408) {
                auto len=std::min<qsizetype>(1408,bytes.size()-i);
                if (udp->writeDatagram(bytes.constData()+i,len,host,quint16(s.port))!=len) throw std::runtime_error(udp->errorString().toStdString());
            }
        }
        pos+=data.size();
        if (paced) std::this_thread::sleep_until(began+std::chrono::microseconds(pos*1000000/s.rate));
    }
    if (cancel.load()) throw std::runtime_error("输出已停止");
    if (s.type==Output::File && !file.commit()) throw std::runtime_error(file.errorString().toStdString());
}
} // namespace sdrx::radio
