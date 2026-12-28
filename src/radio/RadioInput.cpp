#include "radio/RadioInput.h"
#include "radio/RemoteFrames.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QThread>
#include <QUdpSocket>
#include <QtEndian>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
namespace {
void fail(const QString& reason){throw std::runtime_error(reason.toStdString());}
// Single Kiwi sound stream. Limit the handshake, fragmented messages and each frame
// independently. The worker owns the socket and checks cancellation between reads.
class KiwiSocket {
public:
    KiwiSocket(const std::string& host,int port,const std::atomic<bool>& stop):stop_(stop){
        socket_.setReadBufferSize(256*1024);socket_.connectToHost(QString::fromStdString(host),quint16(port));
        QElapsedTimer wait;wait.start();while(!stop_ && !socket_.waitForConnected(50)){
            if(wait.elapsed()>5000 || socket_.state()==QAbstractSocket::UnconnectedState)fail(socket_.errorString());
        }
        QByteArray key(16,0);for(char& v:key)v=char(QRandomGenerator::global()->generate());key=key.toBase64();
        QByteArray name=QByteArray::fromStdString(host);if(name.contains(':'))name='['+name+']';
        QByteArray request="GET /"+QByteArray::number(QDateTime::currentMSecsSinceEpoch())+"/SND HTTP/1.1\r\nHost: "+name+':'+QByteArray::number(port)+"\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: "+key+"\r\n\r\n";
        socket_.write(request);socket_.flush();
        QByteArray response;
        while(!response.contains("\r\n\r\n")){if(stop_)throw std::runtime_error("连接已取消");if(wait.elapsed()>6000 || response.size()>16384)throw std::runtime_error("Kiwi WebSocket 握手超时或响应过长");receive(response);}
        auto split=response.indexOf("\r\n\r\n"); pending_=response.mid(split+4);auto lines=response.first(split).split('\n');
        auto expected=QCryptographicHash::hash(key+"258EAFA5-E914-47DA-95CA-C5AB0DC85B11",QCryptographicHash::Sha1).toBase64();bool verified=false;
        if(!lines.first().startsWith("HTTP/1.1 101 "))fail(QString::fromUtf8(lines.first().left(80)));
        for(auto l:lines){auto p=l.indexOf(':');if(p>0 && l.first(p).toLower()=="sec-websocket-accept")verified=l.mid(p+1).trimmed()==expected;}
        if(!verified)throw std::runtime_error("无效的 Kiwi WebSocket 握手");
    }
    void send(QByteArray message,int opcode=1){
        if(message.size()>125)throw std::runtime_error("Kiwi 控制报文过长");
        QByteArray frame;frame.append(char(128|opcode));frame.append(char(128|message.size()));
        std::array<char,4> mask{};qToLittleEndian(QRandomGenerator::global()->generate(),mask.data());frame.append(mask.data(),4);
        for(qsizetype i=0;i<message.size();++i)frame.append(message[i]^mask[i%4]);
        if(socket_.write(frame)!=frame.size())fail(socket_.errorString());socket_.flush();
    }
    QByteArray read(){
        if (pending_.size()<2 || needInput_) { receive(pending_); needInput_=false; }
        while(pending_.size()>=2){unsigned first=quint8(pending_[0]),second=quint8(pending_[1]);int opcode=first&15;quint64 length=second&127;qsizetype header=2;
            if((first&0x70) || (second&128))throw std::runtime_error("不支持的 Kiwi WebSocket 帧");
            if(length==126){if(pending_.size()<4){needInput_=true;return {};}length=qFromBigEndian<quint16>(pending_.constData()+2);header=4;}
            else if(length==127){if(pending_.size()<10){needInput_=true;return {};}length=qFromBigEndian<quint64>(pending_.constData()+2);header=10;}
            if(length>131072 || fragment_.size()+length>262144)throw std::runtime_error("Kiwi 数据帧超长");
            if(quint64(pending_.size()-header)<length){needInput_=true;return {};}
            auto payload=pending_.mid(header,qsizetype(length));pending_.remove(0,header+qsizetype(length));
            if(opcode==8)throw std::runtime_error("Kiwi 接收机已关闭连接");
            if(opcode==9){send(payload,10);continue;}if(opcode==10)continue;
            if(opcode==0 && fragmented_){fragment_+=payload;if(first&128){fragmented_=false;return std::exchange(fragment_,{});}continue;}
            if((opcode!=1 && opcode!=2) || fragmented_)throw std::runtime_error("无效的 Kiwi 分段消息");
            if(first&128)return payload;fragmented_=true;fragment_=std::move(payload);
        }
        return {};
    }
private:
    void receive(QByteArray& buffer){if(socket_.state()==QAbstractSocket::UnconnectedState)fail(socket_.errorString());if(socket_.bytesAvailable() || socket_.waitForReadyRead(15))buffer+=socket_.read(131072);}
    const std::atomic<bool>& stop_;QTcpSocket socket_;QByteArray pending_,fragment_;bool fragmented_=false, needInput_=false;
};
}
RadioInput::RadioInput(Input kind,InputSettings settings,double hz,bool paceReads):paceReads_(paceReads),kind_(kind),settings_(std::move(settings)),
    initial_{kind==Input::Kiwi?"KiwiSDR":kind==Input::Remote?"Remote I/Q · Cauchy MDS":"UDP · CF32",kind==Input::Kiwi?"kiwi":kind==Input::Remote?"remoteiq":"udp_iq",double(kind==Input::Kiwi?12000:settings_.rate),hz},rate_(initial_.sampleRate),center_(hz),readCenter_(hz){}
RadioInput::~RadioInput(){stop();}
SourceInfo RadioInput::streamInfo()const{auto s=initial_;s.sampleRate=rate_;s.centerFrequency=center_;return s;}
void RadioInput::resetQueueLocked() {
    queue_.reset();
    interpolation_.clear(); queuedGap_={};
    primed_ = false;
    cursor_ = 0;
    clockRatio_ = 1;
    ready_ = false;
}
bool RadioInput::setCenterFrequency(double hz) {
    if (!validReceiveFrequency(hz)) return false;
    std::lock_guard lock(mutex_);
    if (hz == center_) return true;
    if (kind_ == Input::Remote && ready_) return false;
    resetQueueLocked();
    center_ = hz;
    return true;
}
bool RadioInput::start(std::string* error){
    stop(); if(settings_.port<1 || settings_.port>65535 || settings_.host.empty() || initial_.sampleRate<1000 || initial_.sampleRate>100e6){if(error)*error="网络 I/Q 参数无效";return false;}
    {std::lock_guard lock(mutex_);error_.clear();losses_={};resetQueueLocked();}
    pacer_.reset(); rate_=initial_.sampleRate;stop_=false;ready_=false;failed_=false;dropped_=0;
    worker_.reset(QThread::create([this]{try{if(kind_==Input::Kiwi)receiveKiwi();else receiveUdp();}catch(const std::exception& e){if(!stop_){std::lock_guard lock(mutex_);error_=e.what();failed_=true;ready_=false;}}}));worker_->start();return true;
}
void RadioInput::stop(){requestStop();if(worker_){worker_->wait();worker_.reset();}ready_=false;}
std::string RadioInput::lastError()const{std::lock_guard lock(mutex_);return error_;}
std::ptrdiff_t RadioInput::read(cf32* out,std::size_t count) {
    if (failed_) return -1;
    if (kind_ != Input::Remote) {
        std::lock_guard lock(mutex_);
        const auto n = queue_.read(out, count);
        if (n) {readCenter_ = center_.load();lastGap_=queue_.lastGap();}
        return std::ptrdiff_t(n);
    }
    if (!count) return 0;
    double rate;
    {
        std::lock_guard lock(mutex_);
        rate=rate_.load();
        const auto target=std::clamp<std::size_t>(std::size_t(rate*.10),remoteFrameSamples*2,queue_.capacity()/2);
        const auto fill=queue_.readAvailable();
        if (!primed_) {
            if (fill<target && queue_.untilGap()==fill) return 0;
            pacer_.reset(); primed_=true;
        }
        // Consume a mark only after the previous interpolation tail drained.
        // A discontinuous sample must never be the right tap of the old run.
        if (fill && !queue_.untilGap() && interpolation_.empty()) {
            interpolation_.resize(1); queue_.read(interpolation_.data(),1);
            queuedGap_=queue_.lastGap();
            cursor_=0; clockRatio_=1;
        }
        const auto continuous=queue_.untilGap();
        const bool atBoundary=continuous<queue_.readAvailable();
        const auto available=interpolation_.size()+continuous;
        const double wanted=1+std::clamp((double(fill)-target)/target*.002,-.003,.003);
        clockRatio_+=-std::expm1(-double(count)/rate)*(wanted-clockRatio_);
        auto need=std::size_t(std::floor(cursor_+count*clockRatio_))+2;
        if (available<need) {
            if (!atBoundary || !available) {primed_=false;return 0;}
            count=std::min(count,std::size_t(std::ceil((available-cursor_)/clockRatio_)));
            need=available;
        }
        const auto kept=interpolation_.size();
        if (need>kept) {
            interpolation_.resize(need); queue_.read(interpolation_.data()+kept,need-kept);
        }
        for (std::size_t i=0;i<count;++i) {
            const auto first=std::min(std::size_t(cursor_),interpolation_.size()-1);
            const auto second=std::min(first+1,interpolation_.size()-1);
            out[i]=interpolation_[first]+float(cursor_-first)*(interpolation_[second]-interpolation_[first]);
            cursor_+=clockRatio_;
        }
        const auto used=std::min(std::size_t(cursor_),interpolation_.size());
        interpolation_.erase(interpolation_.begin(),interpolation_.begin()+used);
        cursor_=interpolation_.empty() ? 0 : cursor_-used;
        readCenter_=center_.load(); lastGap_=std::exchange(queuedGap_,{});
    }
    return pacer_.wait(count,rate,paceReads_) ? std::ptrdiff_t(count) : 0;
}
void RadioInput::publishLocked(std::span<const cf32> iq) {
    const auto skipped=iq.size()-queue_.write(iq.data(),iq.size());
    losses_.queueDropped+=skipped; dropped_+=skipped;
    ready_=true;
}
void RadioInput::receiveUdp(){
    QUdpSocket socket;QHostAddress addr;if(!addr.setAddress(QString::fromStdString(settings_.host)) || !socket.bind(addr,quint16(settings_.port)))fail(socket.errorString());
    socket.setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption,4*1024*1024);
    QByteArray data(65536,0);std::vector<cf32> block;RemoteDecoder remote;
    QElapsedTimer lastValid;
    std::size_t previousSamples=0;
    while(!stop_){if(!socket.hasPendingDatagrams() && !socket.waitForReadyRead(30))continue;
        auto n=socket.readDatagram(data.data(),data.size());if(n<=0)continue;
        if(kind_==Input::Remote){remote.push({reinterpret_cast<const std::uint8_t*>(data.constData()),std::size_t(n)},[&](auto iq,double rate,double hz){
            std::lock_guard lock(mutex_);
            if (ready_ && rate != rate_) throw std::runtime_error("远端 I/Q 采样率已改变，请重连以重新标定");
            if (hz != center_) resetQueueLocked();
            rate_=rate; center_=hz;
            const auto gap=remote.lastGap();
            queue_.mark(gap);
            dropped_+=gap.samples;
            losses_.repairedShards=remote.repaired; losses_.lostFrames=remote.lost;
            losses_.lostFrameSamples=remote.lostSamples; losses_.unknownFrames=remote.unknownFrames;
            losses_.restarts=remote.restarts;
            publishLocked(iq);
        });continue;}
        if (n%8) continue;
        block.resize(n/8);
        bool valid=true;
        for (std::size_t i=0;i<block.size();++i) {
            const auto* p=data.constData()+8*i;
            const float a=std::bit_cast<float>(qFromLittleEndian<quint32>(p));
            const float b=std::bit_cast<float>(qFromLittleEndian<quint32>(p+4));
            if (!std::isfinite(a) || !std::isfinite(b)) {valid=false;break;}
            block[i]={a,b};
        }
        if (!valid) continue;
        std::lock_guard lock(mutex_);
        // Raw CF32 datagrams carry neither timestamps nor sequence numbers.
        // Re-anchor UTC after a long outage without inventing a sample count.
        const auto timeout=std::max(2000.,3000.*std::max(previousSamples,block.size())/rate_.load());
        if (ready_ && lastValid.isValid() && lastValid.elapsed()>timeout) {
            SampleGap gap;
            gap.add(Gap::Clock);
            queue_.mark(gap);
        }
        lastValid.start();
        previousSamples=block.size();
        publishLocked(block);
    }
}
void RadioInput::receiveKiwi() {
    KiwiSocket socket(settings_.host, settings_.port, stop_);
    socket.send("SET auth t=kiwi p=");
    QElapsedTimer keepalive, timeout;
    keepalive.start();
    timeout.start();
    std::optional<double> tuned, pending;
    std::optional<quint32> previousSequence;
    std::vector<cf32> iq;
    bool configured = false;
    while (!stop_) {
        const auto msg = socket.read();
        if (msg.startsWith("MSG")) {
            for (const auto& token : msg.mid(4).trimmed().split(' ')) {
                if (token.startsWith("badp=") && token != "badp=0") throw std::runtime_error("Kiwi 接收机拒绝访问");
                if (token.startsWith("too_busy") || (token.startsWith("down=") && token != "down=0")) throw std::runtime_error("Kiwi 接收机忙或离线");
                if (token.startsWith("audio_rate=")) socket.send("SET AR OK in=" + token.mid(11) + " out=44100");
                if (!token.startsWith("sample_rate=")) continue;
                bool ok = false;
                const auto rate = token.mid(12).toDouble(&ok);
                if (!ok || !(rate >= 8000 && rate <= 192000)) throw std::runtime_error("Kiwi 采样率无效");
                if (configured && rate != rate_) throw std::runtime_error("Kiwi 采样率已改变，请重连以重新标定");
                rate_ = rate;
                if (configured) continue;
                configured = true;
                socket.send("SET ident_user=SDRX");
                socket.send("SET compression=0");
                socket.send("SET agc=1 hang=0 thresh=-100 slope=6 decay=1000 manGain=50");
            }
        }
        if (configured && msg.startsWith("SND") && msg.size() > 20 && (msg.size()-20) % 4 == 0) {
            const auto flags = quint8(msg[3]);
            const bool iqPacket = (flags & 0x08) && !(flags & 0x10);
            // Commands and samples travel independently. Only NEW_FREQ on an IQ
            // packet acknowledges a tune. Keep at most one command awaiting it.
            if (iqPacket && pending && (flags & 0x04)) {
                tuned = pending;
                pending.reset();
                previousSequence.reset();
            }
            if (iqPacket && tuned && !pending && *tuned == center_) {
                const auto sequence = qFromLittleEndian<quint32>(msg.constData()+4);
                iq.resize((msg.size()-20)/4);
                const auto decode = [flags](const char* p) {
                    return ((flags & 0x80) ? qFromLittleEndian<qint16>(p) : qFromBigEndian<qint16>(p)) / 32768.f;
                };
                for (std::size_t i = 0; i < iq.size(); ++i) {
                    const char* p = msg.constData()+20+4*i;
                    iq[i] = {decode(p), decode(p+2)};
                }
                std::lock_guard lock(mutex_);
                if (*tuned == center_) {
                    if (previousSequence) {
                        const auto distance = sequence - *previousSequence;
                        if (distance==0 || distance>=0x80000000u) continue;
                        if (distance>1) {
                            SampleGap gap;
                            if (distance<10000) {
                                const auto skipped=(distance-1)*iq.size();
                                dropped_+=skipped; gap.add(Gap::NetworkPacket,skipped,distance-1);
                            } else gap.add(Gap::SenderRestart);
                            queue_.mark(gap);
                        }
                    }
                    previousSequence = sequence;
                    publishLocked(iq);
                    timeout.restart();
                }
            }
        }
        const double requested = center_.load();
        if (configured && !pending && tuned != requested) {
            socket.send("SET mod=iq low_cut=-5000 high_cut=5000 freq=" + QByteArray::number(requested/1000,'f',3));
            pending = requested;
        }
        if (keepalive.elapsed() >= 3000) { socket.send("SET keepalive"); keepalive.restart(); }
        if (timeout.elapsed() > 12000) throw std::runtime_error("Kiwi 未返回当前频率的 I/Q 数据");
    }
}
} // namespace sdrx::radio
