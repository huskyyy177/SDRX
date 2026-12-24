#include "core/NetworkIqSource.h"
#include "core/StreamSequence.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QNetworkDatagram>
#include <QNetworkProxy>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QUdpSocket>
#include <QtEndian>

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace sdrx {
namespace {
constexpr int handshakeTimeoutMs = 4000;
constexpr int iqTimeoutMs = 5000;
constexpr int tuneSettleMs = 100;
constexpr qsizetype maxSpyBody = 1 << 20;
constexpr int minRate = 24000;
constexpr int maxRate = 100000000;
constexpr quint32 spyProtocol = (2u << 24) | 1700u;
constexpr quint16 rfState = 0x0018;
constexpr quint16 rfFrequency = 0x0020;
constexpr quint16 rfGain = 0x0038;
constexpr quint16 rfRate = 0x00b8;
constexpr quint16 rfName = 0x0001;

void append32(QByteArray& bytes, quint32 value) {
    char word[4];
    qToLittleEndian(value, word);
    bytes.append(word, sizeof(word));
}

QByteArray spyCommand(quint32 command, const QByteArray& body) {
    QByteArray bytes;
    append32(bytes, command);
    append32(bytes, static_cast<quint32>(body.size()));
    return bytes + body;
}

QByteArray spySetting(quint32 key, quint32 value) {
    QByteArray body;
    append32(body, key);
    append32(body, value);
    return spyCommand(2, body);
}

QByteArray rfCommand(quint16 item, const QByteArray& payload = {}, bool query = false) {
    QByteArray message(4, '\0');
    qToLittleEndian(static_cast<quint16>((4 + payload.size()) | (query ? 0x2000 : 0)), message.data());
    qToLittleEndian(item, message.data() + 2);
    return message + payload;
}

QByteArray rfTune(quint64 hz) {
    QByteArray payload(6, '\0'); // RX channel zero, then a 40-bit frequency.
    qToLittleEndian(static_cast<quint32>(hz), payload.data() + 1);
    payload[5] = static_cast<char>(hz >> 32);
    return rfCommand(rfFrequency, payload);
}

float unpackComponent(const char* data, int bytes) {
    switch (bytes) {
    case 1: return (static_cast<unsigned char>(*data) - 128) / 128.0f;
    case 2: return qFromLittleEndian<qint16>(data) / 32768.0f;
    case 3: {
        const int value = static_cast<unsigned char>(data[0]) | (static_cast<unsigned char>(data[1]) << 8)
                          | (static_cast<unsigned char>(data[2]) << 16);
        return ((value ^ 0x800000) - 0x800000) / 8388608.0f;
    }
    case 4: {
        const float value = std::bit_cast<float>(qFromLittleEndian<quint32>(data));
        return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
    }
    default: return 0;
    }
}

bool decodeIq(const QByteArray& bytes, qsizetype header, int width, float scale, std::vector<cf32>& output) {
    const auto payload = bytes.size() - header;
    if (payload <= 0 || payload % (width * 2) != 0) return false;
    const auto count = static_cast<std::size_t>(payload / (width * 2));
    output.resize(count);
    const char* sample = bytes.constData() + header;
    for (auto& iq : output) {
        iq = {unpackComponent(sample, width) * scale, unpackComponent(sample + width, width) * scale};
        sample += width * 2;
    }
    return true;
}

bool validHost(const std::string& host) { return !host.empty() && host.size() <= 253; }
bool send(QTcpSocket& socket, const QByteArray& bytes) {
    return socket.bytesToWrite() < 8192 && socket.write(bytes) == bytes.size();
}
} // namespace

NetworkIqSource::NetworkIqSource(SpyServerSettings settings, double centerHz)
    : spy_(true), spySettings_(std::move(settings)), info_{"Airspy SpyServer", "spyserver", 240000.0, centerHz},
      rate_(info_.sampleRate) { setCenterFrequency(centerHz); }

NetworkIqSource::NetworkIqSource(RfspaceSettings settings, double centerHz)
    : spy_(false), rfSettings_(std::move(settings)), info_{"RFSPACE", "rfspace", static_cast<double>(rfSettings_.sampleRate), centerHz},
      rate_(info_.sampleRate) { setCenterFrequency(centerHz); }

NetworkIqSource::~NetworkIqSource() { stop(); }

SourceInfo NetworkIqSource::streamInfo() const {
    auto snapshot = info_;
    snapshot.sampleRate = rate_.load();
    const auto current = streamCenter_.load();
    const auto center = current && ready_.load() ? current : requestedCenter_.load();
    if (center) snapshot.centerFrequency = static_cast<double>(center) + rfSettings_.frequencyShiftHz;
    return snapshot;
}

double NetworkIqSource::lastReadCenterFrequency() const {
    const auto center = readCenter_.load();
    return center ? static_cast<double>(center) + rfSettings_.frequencyShiftHz : 0.0;
}

NetworkIqStatus NetworkIqSource::status() const {
    const std::lock_guard lock(mutex_);
    auto snapshot = status_;
    snapshot.lostPackets = lostPackets_.load();
    return snapshot;
}

std::string NetworkIqSource::lastError() const {
    const std::lock_guard lock(mutex_);
    return error_;
}

void NetworkIqSource::fail(const std::string& message) {
    const std::lock_guard lock(mutex_);
    if (stopping_.load() || failed_.load()) return;
    error_ = message;
    ready_.store(false);
    failed_.store(true);
}

bool NetworkIqSource::start(std::string* error) {
    stop();
    const auto& host = spy_ ? spySettings_.host : rfSettings_.host;
    const int port = spy_ ? spySettings_.port : rfSettings_.port;
    const bool valid = spy_
        ? spySettings_.decimation >= -1 && spySettings_.decimation <= 16 && spySettings_.format >= 1
            && spySettings_.format <= 4 && spySettings_.gainIndex >= -1 && spySettings_.gainIndex <= 65535
        : validRfspaceFormat(rfSettings_.sampleRate, rfSettings_.bits) && validRfspaceAttenuation(rfSettings_.attenuationDb);
    if (!valid || !validHost(host) || port < 1 || port > 65535 || requestedCenter_.load() == 0) {
        if (error) *error = "网络信号源地址、中心频率或流参数无效";
        return false;
    }
    {
        const std::lock_guard lock(mutex_);
        status_ = {};
        error_.clear();
        queue_.reset();
    }
    rate_.store(info_.sampleRate);
    streamCenter_.store(0);
    readCenter_.store(0);
    failed_.store(false);
    dropped_.store(0);
    lostPackets_.store(0);
    stopping_.store(false);
    worker_.reset(QThread::create([this] {
        try { if (spy_) runSpyServer(); else runRfspace(); }
        catch (const std::exception& error) { fail(error.what()); }
    }));
    worker_->setObjectName(spy_ ? QStringLiteral("SpyServer transport") : QStringLiteral("RFSPACE transport"));
    worker_->start();
    return true;
}

void NetworkIqSource::stop() {
    requestStop();
    if (worker_) {
        worker_->wait();
        worker_.reset();
    }
    ready_.store(false);
}

bool NetworkIqSource::setCenterFrequency(double hz) {
    const auto maximum = spy_ ? kSpyServerMaxFrequency : kRfspaceMaxFrequency;
    const auto radioHz = std::round(hz - rfSettings_.frequencyShiftHz);
    const std::lock_guard lock(mutex_);
    if (!validReceiveFrequency(hz) || !(radioHz >= 1.0 && radioHz <= static_cast<double>(maximum))) {
        error_ = "中心频率超出接收机的调谐范围，请检查变频器偏移";
        return false;
    }
    const auto frequency = static_cast<std::uint64_t>(radioHz);
    if (worker_ && !stopping_.load() && status_.maxFrequency > 0
        && (!status_.canTune || frequency < status_.minFrequency || frequency > status_.maxFrequency)) {
        error_ = status_.canTune ? "频率超出服务器报告的范围" : "服务器当前不允许控制中心频率";
        return false;
    }
    error_.clear();
    if (requestedCenter_.exchange(frequency) != frequency) {
        ++tuneVersion_;status_.tune.pending=true;status_.tune.roundTripMs=status_.tune.settleMs=-1;
        status_.tune.discarded+=queue_.readAvailable();
        ready_.store(false);
        queue_.reset();
    }
    return true;
}

std::ptrdiff_t NetworkIqSource::read(cf32* dst, std::size_t count) {
    const std::lock_guard lock(mutex_);
    if (stopping_.load()) return 0;
    if (failed_.load()) return -1;
    const auto received = queue_.read(dst, count);
    if (received) readCenter_.store(streamCenter_.load());
    return static_cast<std::ptrdiff_t>(received);
}

void NetworkIqSource::discard(std::size_t count) {
    std::lock_guard lock(mutex_);status_.tune.discarded+=count;
}
void NetworkIqSource::publish(const cf32* samples,std::size_t count,std::uint64_t center,
                              std::uint64_t version,SampleGap gap,double settlingMs,std::uint32_t sequence) {
    const std::lock_guard lock(mutex_);
    if (stopping_.load() || failed_.load()) return;
    if (requestedCenter_.load()!=center || version!=tuneVersion_) {
        status_.tune.discarded+=count;return;
    }
    // Some SpyServer implementations use zero on every IQ message. Without
    // a counter, a measured packet loss of 0% would be misleading.
    if (gap.has(Gap::SenderRestart)) status_.hasSequence = false;
    status_.hasSequence |= !spy_ || sequence != 0;
    ++status_.acceptedPackets;
    streamCenter_.store(center);
    if (gap.has(Gap::SenderRestart)) {
        ++status_.tune.restarts;
        status_.tune.discarded+=queue_.readAvailable();queue_.reset();
    }
    if (gap.has(Gap::NetworkPacket)) {
        lostPackets_.fetch_add(gap.frames);
        if (gap.unknown) status_.tune.unknownPackets+=gap.frames;
        dropped_.fetch_add(gap.samples);
    }
    queue_.mark(gap);
    const auto written=queue_.write(samples,count);
    dropped_.fetch_add(count-written);
    if (written) {
        if (status_.tune.pending) status_.tune.settleMs=settlingMs;
        status_.tune.pending=false;ready_.store(true);
    }
}

void NetworkIqSource::runSpyServer() {
    QEventLoop loop;
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.setReadBufferSize(maxSpyBody + 20);
    QTimer watch;
    QElapsedTimer activity, tuneTimer;
    IqSequence iqSeq(IqSequence::Format::Spy32);
    bool awaiting=false;
    std::uint64_t version=0;
    activity.start();
    QByteArray deviceInfo, sync;
    std::vector<cf32> samples;
    quint64 center = 0;
    bool started = false;
    bool receivedIq = false;
    bool canTune = false;
    const auto disconnect = [&](const std::string& message) { fail(message); loop.quit(); };
    const auto startIq = [&] {
        if (started || deviceInfo.size() < 48 || sync.size() < 36) return;
        const auto dev = [&](int offset) { return qFromLittleEndian<quint32>(deviceInfo.constData() + offset); };
        const auto state = [&](int offset) { return qFromLittleEndian<quint32>(sync.constData() + offset); };
        const auto minDecimation = dev(40);
        const auto maxDecimation = std::min(dev(16), 16u);
        const auto rate = dev(8);
        if (minDecimation > maxDecimation || rate < minRate || rate > maxRate) {
            disconnect("SpyServer 报告了无效采样率或抽取范围");
            return;
        }
        const int depth = spySettings_.decimation < 0 ? static_cast<int>(minDecimation) : spySettings_.decimation;
        const double sampleRate = std::ldexp(static_cast<double>(rate), -depth);
        if (depth < static_cast<int>(minDecimation) || depth > static_cast<int>(maxDecimation) || sampleRate < minRate) {
            disconnect("SpyServer 不支持该抽取级别，或输出速率低于 24 kSa/s");
            return;
        }
        const auto forced = dev(44);
        const auto format = forced ? forced : static_cast<quint32>(spySettings_.format);
        const auto minimum = std::max(1u, dev(28));
        const auto maximum = dev(32);
        if (format < 1 || format > 4 || maximum < minimum) {
            disconnect("SpyServer 的 IQ 格式或调谐范围不受支持");
            return;
        }
        canTune = state(0) != 0;
        const auto remoteMin = state(20);
        const auto remoteMax = state(24);
        const auto lo = remoteMin && remoteMax >= remoteMin ? std::max(minimum, remoteMin) : minimum;
        const auto hi = remoteMax >= lo ? std::min(maximum, remoteMax) : maximum;
        if (hi < lo) { disconnect("SpyServer 没有可用的调谐范围"); return; }
        {
            const std::lock_guard lock(mutex_);
            version=tuneVersion_;
            center = canTune ? std::clamp<quint64>(requestedCenter_.load(), lo, hi) : state(12);
            if (center == 0) center = state(8);
            if (center != 0) requestedCenter_.store(center);
            streamCenter_.store(center);
            status_.device = dev(0) == 1 ? "Airspy R2 / Mini" : dev(0) == 2 ? "Airspy HF+" : dev(0) == 3 ? "RTL-SDR" : dev(0) == 4 ? "AOR IQ" : "SpyServer";
            status_.canTune = canTune;
            status_.minDecimation = static_cast<int>(minDecimation);
            status_.maxDecimation = static_cast<int>(maxDecimation);
            status_.decimation = depth;
            status_.format = static_cast<int>(format);
            status_.maxGainIndex = static_cast<int>(std::min(dev(24), 65535u));
            status_.minFrequency = lo;
            status_.maxFrequency = hi;
        }
        if (center == 0) { disconnect("SpyServer 未提供有效中心频率"); return; }
        rate_.store(sampleRate);
        QByteArray commands = spySetting(0, 1) + spySetting(100, format) + spySetting(102, static_cast<quint32>(depth));
        if (canTune) {
            commands += spySetting(101, static_cast<quint32>(center));
            if (spySettings_.gainIndex >= 0 && dev(24) != 0)
                commands += spySetting(2, std::min(static_cast<quint32>(spySettings_.gainIndex), dev(24)));
        }
        commands += spySetting(103, 0); // No client boost. Integer IQ carries the server's digital gain in the header.
        commands += spySetting(1, 1);
        awaiting=canTune && center!=(state(12)?state(12):state(8));
        tuneTimer.start();
        started = send(socket, commands);
        if (!started) disconnect("无法设置 SpyServer IQ 流");
    };
    QObject::connect(&socket, &QTcpSocket::connected, &loop, [&] {
        QByteArray body;
        append32(body, spyProtocol);
        body += "SDRX";
        if (!send(socket, spyCommand(0, body))) disconnect("无法发送 SpyServer 握手");
    });
    QObject::connect(&socket, &QTcpSocket::readyRead, &loop, [&] {
        while (!stopping_.load() && !failed_.load() && socket.bytesAvailable() >= 20) {
            const auto header = socket.peek(20);
            if (header.size() != 20) return;
            const auto protocol = qFromLittleEndian<quint32>(header.constData());
            const auto type = qFromLittleEndian<quint32>(header.constData() + 4);
            const auto stream = qFromLittleEndian<quint32>(header.constData() + 8);
            const auto sequence=qFromLittleEndian<quint32>(header.constData()+12);
            const auto size = qFromLittleEndian<quint32>(header.constData() + 16);
            if ((protocol >> 24) != 2u || size > maxSpyBody) { disconnect("SpyServer 协议版本或消息长度无效"); return; }
            if (socket.bytesAvailable() < 20 + static_cast<qint64>(size)) return;
            socket.skip(20);
            const auto body = socket.read(size);
            const auto message = type & 0xffffu;
            if (message == 0 && !started) { deviceInfo = body; startIq(); }
            else if (message == 1 && body.size() >= 36) {
                if (!started) { sync = body; startIq(); continue; }
                const auto state = [&](int offset) { return qFromLittleEndian<quint32>(body.constData() + offset); };
                const bool controlsDevice = state(0) != 0;
                const auto iqCenter = state(12) ? state(12) : state(8);
                const auto lo = state(20), hi = state(24);
                const std::lock_guard lock(mutex_);
                canTune = status_.canTune = controlsDevice;
                if (lo > 0 && hi >= lo) {
                    status_.minFrequency = lo;
                    status_.maxFrequency = hi;
                }
                if (!canTune && iqCenter && (center!=iqCenter || requestedCenter_!=iqCenter || awaiting)) {
                    center=iqCenter;requestedCenter_=center;version=++tuneVersion_;
                    status_.tune.discarded+=queue_.readAvailable();
                    queue_.reset();ready_=false;awaiting=false;
                    status_.tune.pending=true;status_.tune.roundTripMs=-1;tuneTimer.start();
                    iqSeq.reset();
                } else if (awaiting && iqCenter==center && version==tuneVersion_) {
                    awaiting=false;status_.tune.roundTripMs=tuneTimer.nsecsElapsed()/1.e6;
                    iqSeq.reset();
                }
            }
            else if (started && stream == 1 && message >= 100 && message <= 103) {
                const int width = static_cast<int>(message - 99);
                const auto gainDb = std::min(type >> 16, 160u);
                const float scale = std::pow(10.0f, -static_cast<float>(gainDb) / 20.0f);
                if (!decodeIq(body, 0, width, scale, samples)) { disconnect("SpyServer IQ 数据长度无效"); return; }
                receivedIq = true;
                activity.restart();
                if (awaiting) {discard(samples.size());continue;}
                const auto observed=iqSeq.next(sequence,samples.size());
                if (observed.accept) publish(samples.data(),samples.size(),center,version,observed.gap,tuneTimer.elapsed(),sequence);
            }
        }
    });
    QObject::connect(&socket, &QTcpSocket::errorOccurred, &loop, [&] { disconnect(socket.errorString().toStdString()); });
    QObject::connect(&watch, &QTimer::timeout, &loop, [&] {
        if (stopping_.load()) { loop.quit(); return; }
        if (activity.elapsed() > (receivedIq ? iqTimeoutMs : handshakeTimeoutMs)) {
            disconnect(started ? "SpyServer 未发送 IQ。请检查服务端是否允许 IQ 串流" : "SpyServer 握手超时");
            return;
        }
        const auto target = requestedCenter_.load();
        if (awaiting && tuneTimer.elapsed()>handshakeTimeoutMs) {
            disconnect("SpyServer 未确认请求的频率，已丢弃待定期间的 I/Q");return;
        }
        if (started && canTune && (target!=center || version!=tuneVersion_)) {
            if (!send(socket, spySetting(101, static_cast<quint32>(target)))) { disconnect("SpyServer 调谐命令发送失败"); return; }
            center=target;version=tuneVersion_;awaiting=true;
            tuneTimer.start();
        }
    });
    socket.connectToHost(QString::fromStdString(spySettings_.host), static_cast<quint16>(spySettings_.port));
    watch.start(35);
    if (!failed_.load() && !stopping_.load()) loop.exec();
    if (started && socket.state() == QAbstractSocket::ConnectedState) {
        socket.write(spySetting(1, 0));
        socket.flush();
    }
}

void NetworkIqSource::runRfspace() {
    QEventLoop loop;
    QTcpSocket tcp;
    QUdpSocket udp;
    tcp.setProxy(QNetworkProxy::NoProxy);
    udp.setProxy(QNetworkProxy::NoProxy);
    tcp.setReadBufferSize(16384);
    QTimer watch;
    QElapsedTimer activity, settling, heartbeat, tuneTimer;
    activity.start();
    const auto port = static_cast<quint16>(rfSettings_.port);
    const int width = rfSettings_.bits / 8;
    quint64 center = 0;
    std::optional<quint64> pendingTune;
    IqSequence iqSeq(IqSequence::Format::NetSdr16);
    std::uint64_t version=0;
    std::vector<cf32> samples;
    bool started = false;
    bool receivedIq = false;
    QHostAddress peer;
    const auto disconnect = [&](const std::string& message) { fail(message); loop.quit(); };
    const auto requestTune = [&](quint64 hz) {
        if (!send(tcp, rfTune(hz))) return false;
        version=tuneVersion_;
        pendingTune = hz;
        tuneTimer.start();
        return true;
    };
    QObject::connect(&tcp, &QTcpSocket::connected, &loop, [&] {
        peer = tcp.peerAddress();
        const auto address = peer.protocol() == QAbstractSocket::IPv6Protocol ? QHostAddress(QHostAddress::AnyIPv6)
                                                                             : QHostAddress(QHostAddress::AnyIPv4);
        if (!udp.bind(address, port, QUdpSocket::DontShareAddress)) {
            disconnect("RFSPACE 无法绑定本机 UDP 端口 " + std::to_string(port) + ": " + udp.errorString().toStdString());
            return;
        }
        udp.setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption, 1 << 20);
        udp.writeDatagram(QByteArray(1, 'Z'), peer, port);
        QByteArray rate(1, '\0');
        append32(rate, static_cast<quint32>(rfSettings_.sampleRate));
        const auto commands = rfCommand(rfName, {}, true) + rfCommand(rfState, QByteArray::fromHex("00010000"))
                              + rfCommand(rfRate, rate);
        if (!send(tcp, commands)) disconnect("RFSPACE 采样率请求发送失败");
    });
    QObject::connect(&tcp, &QTcpSocket::readyRead, &loop, [&] {
        while (!stopping_.load() && !failed_.load() && tcp.bytesAvailable() >= 2) {
            const auto wire = tcp.peek(2);
            if (wire.size() != 2) return;
            const auto header = qFromLittleEndian<quint16>(wire.constData());
            const auto size = header & 0x1fff;
            if (size < 2) { disconnect("RFSPACE 控制帧无效"); return; }
            if (tcp.bytesAvailable() < size) return;
            const auto message = tcp.read(size);
            if (size == 2 && header >> 13 == 0) { disconnect("RFSPACE 拒绝了控制命令，请检查设备支持的参数"); return; }
            if (size < 4 || header >> 13 > 1) continue;
            const auto item = qFromLittleEndian<quint16>(message.constData() + 2);
            if (item == rfName && size > 4) {
                const std::lock_guard lock(mutex_);
                status_.device = QString::fromUtf8(message.constData() + 4).toStdString();
            } else if (item == rfFrequency && size == 10 && started && message[4] == '\0') {
                const quint64 low = qFromLittleEndian<quint32>(message.constData() + 5);
                const quint64 high = static_cast<unsigned char>(message[9]);
                const quint64 actual = low | (high << 32);
                if (!actual || actual > kRfspaceMaxFrequency
                    || !validReceiveFrequency(static_cast<double>(actual) + rfSettings_.frequencyShiftHz)) {
                    disconnect("RFSPACE 返回的中心频率经偏移后超出范围");
                    return;
                }
                const std::lock_guard lock(mutex_);
                if (pendingTune && *pendingTune!=center && actual==center) continue; // delayed echo of the old LO
                if (version==tuneVersion_ && requestedCenter_.load()==pendingTune.value_or(center)) requestedCenter_.store(actual);
                if (center != actual || pendingTune) {
                    center=actual;
                    status_.tune.pending=true;
                    status_.tune.discarded+=queue_.readAvailable();
                    if (version==tuneVersion_) status_.tune.roundTripMs=pendingTune ? tuneTimer.nsecsElapsed()/1.e6 : -1;
                    queue_.reset();
                    ready_.store(false);
                    settling.start();
                }
                pendingTune.reset();
            } else if (item == rfRate && size == 9 && !started) {
                const auto actualRate = qFromLittleEndian<quint32>(message.constData() + 5);
                if (actualRate > static_cast<unsigned>(kRfspaceMaxRate16)
                    || !validRfspaceFormat(static_cast<int>(actualRate), rfSettings_.bits)) {
                    disconnect("RFSPACE 返回的采样率超出所选位深的范围");
                    return;
                }
                rate_.store(actualRate);
                {
                    const std::lock_guard lock(mutex_);
                    status_.canTune = true;
                    status_.maxFrequency = kRfspaceMaxFrequency;
                    status_.format = rfSettings_.bits;
                }
                QByteArray gain(2, '\0');
                gain[1] = static_cast<char>(rfSettings_.attenuationDb);
                QByteArray state = QByteArray::fromHex("80020000");
                if (width == 3) state[2] = static_cast<char>(0x80);
                started = requestTune(requestedCenter_.load())
                    && send(tcp, rfCommand(rfGain, gain) + rfCommand(rfState, state));
                if (!started) { disconnect("无法启动 RFSPACE IQ 流"); return; }
                heartbeat.start();
            }
        }
    });
    QObject::connect(&udp, &QUdpSocket::readyRead, &loop, [&] {
        while (!stopping_.load() && udp.hasPendingDatagrams()) {
            const auto datagram = udp.receiveDatagram(8191);
            if (!started || datagram.senderAddress() != peer) continue;
            const auto bytes = datagram.data();
            if (bytes.size() <= 4) continue;
            const auto header = qFromLittleEndian<quint16>(bytes.constData());
            if (header >> 13 != 4 || (header & 0x1fff) != bytes.size()) continue;
            // Hardware packet sizes distinguish 16- and 24-bit streams.
            const bool knownPacketSize = width == 2 ? bytes.size() == 1028 || bytes.size() == 516
                                                    : bytes.size() == 1444 || bytes.size() == 388;
            if (!knownPacketSize) continue;
            if (!decodeIq(bytes, 4, width, 1.0f, samples)) continue;
            const auto sequence = qFromLittleEndian<quint16>(bytes.constData() + 2);
            receivedIq=true;activity.restart();
            if (pendingTune || !center || !settling.isValid() || settling.elapsed()<tuneSettleMs) {
                discard(samples.size());continue;
            }
            const auto observed=iqSeq.next(sequence,samples.size());
            if (observed.accept) publish(samples.data(),samples.size(),center,version,observed.gap,tuneTimer.elapsed(),sequence);
        }
    });
    QObject::connect(&tcp, &QTcpSocket::errorOccurred, &loop, [&] { disconnect(tcp.errorString().toStdString()); });
    QObject::connect(&watch, &QTimer::timeout, &loop, [&] {
        if (stopping_.load()) { loop.quit(); return; }
        if (activity.elapsed() > (receivedIq ? iqTimeoutMs : handshakeTimeoutMs)) {
            disconnect(started ? "未收到 RFSPACE UDP IQ，请检查接收机的 UDP 目标及防火墙" : "RFSPACE TCP 配置握手超时");
            return;
        }
        if (!started) return;
        const auto target = requestedCenter_.load();
        if (pendingTune && tuneTimer.elapsed() > handshakeTimeoutMs) {
            disconnect("RFSPACE 调谐确认超时");
            return;
        }
        if (!pendingTune && (target!=center || version!=tuneVersion_) && !requestTune(target)) {
            disconnect("RFSPACE 调谐命令发送失败");
            return;
        }
        if (heartbeat.elapsed() >= 1000) {
            if (!send(tcp, rfCommand(rfState, {}, true))) { disconnect("RFSPACE 心跳发送失败"); return; }
            heartbeat.restart();
        }
    });
    tcp.connectToHost(QString::fromStdString(rfSettings_.host), port);
    watch.start(35);
    if (!failed_.load() && !stopping_.load()) loop.exec();
    if (started && tcp.state() == QAbstractSocket::ConnectedState) {
        tcp.write(rfCommand(rfState, QByteArray::fromHex("00010000")));
        tcp.flush();
    }
}

} // namespace sdrx
