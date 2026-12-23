#include "core/RtlTcpSource.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QNetworkProxy>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QtEndian>
#include <array>
#include <cmath>
#include <utility>

namespace sdrx {
namespace {
constexpr int kHandshakeTimeoutMs = 4000;
constexpr int kIqTimeoutMs = 5000;
constexpr int kRetuneSettleMs = 75;
constexpr int kHeaderBytes = 12;
constexpr int kSocketBufferBytes = 256 * 1024;
constexpr qsizetype kMaxPendingCommands = 4096;

enum Command : quint8 {
    Frequency = 0x01,
    SampleRate = 0x02,
    TunerGainMode = 0x03,
    Gain = 0x04,
    Ppm = 0x05,
};
} // namespace

RtlTcpSource::RtlTcpSource(RtlTcpSettings settings, double centerFrequency)
    : settings_(std::move(settings)), info_{"RTL-TCP", "rtl_tcp", static_cast<double>(settings_.sampleRate), 0.0} {
    requestedPpm_ = settings_.ppm;
    setCenterFrequency(centerFrequency);
}

RtlTcpSource::~RtlTcpSource() { stop(); }

bool RtlTcpSource::start(std::string* error) {
    stop();
    if (settings_.host.empty() || settings_.port < 1 || settings_.port > 65535
        || !validRtlTcpRate(settings_.sampleRate) || requestedFrequency_.load() == 0) {
        if (error) *error = "RTL-TCP 的地址、端口、采样率或中心频率无效";
        return false;
    }
    {
        const std::lock_guard lock(errorMutex_);
        error_.clear();
    }
    {
        const std::lock_guard lock(queueMutex_);
        queue_.reset();tune_={true,true,true};readCenter_=0;
    }
    failed_.store(false, std::memory_order_release);
    dropped_.store(0, std::memory_order_relaxed);
    stopRequested_.store(false, std::memory_order_release);
    worker_.reset(QThread::create([this] { receive(); }));
    worker_->setObjectName(QStringLiteral("RTL-TCP transport"));
    worker_->start();
    return true;
}

void RtlTcpSource::requestStop() { stopRequested_.store(true, std::memory_order_release); }

void RtlTcpSource::stop() {
    requestStop();
    if (worker_) { worker_->wait(); worker_.reset(); }
    ready_.store(false, std::memory_order_release);
}

std::string RtlTcpSource::lastError() const {
    const std::lock_guard lock(errorMutex_);
    return error_;
}

void RtlTcpSource::fail(std::string message) {
    {
        const std::lock_guard lock(errorMutex_);
        error_ = std::move(message);
    }
    ready_.store(false, std::memory_order_release);
    failed_.store(true, std::memory_order_release);
}

std::ptrdiff_t RtlTcpSource::read(cf32* dst, std::size_t maxSamples) {
    if (stopRequested_.load(std::memory_order_acquire)) return 0;
    if (failed_.load(std::memory_order_acquire)) return -1;
    const std::lock_guard lock(queueMutex_);
    const auto count=queue_.read(dst,maxSamples);
    if (count) readCenter_=requestedFrequency_.load();
    return static_cast<std::ptrdiff_t>(count);
}

bool RtlTcpSource::setCenterFrequency(double hz) {
    if (!std::isfinite(hz) || hz < 1.0 || hz > kRtlTcpMaxFrequency) return false;
    const auto frequency = static_cast<std::uint32_t>(std::llround(hz));
    const std::lock_guard lock(queueMutex_);
    if (frequency != requestedFrequency_.load(std::memory_order_relaxed)) {
        ready_.store(false, std::memory_order_release);
        tune_.discarded+=queue_.readAvailable();tune_.pending=true;tune_.settleMs=-1;
        queue_.reset();++tuneRequest_;
        requestedFrequency_.store(frequency, std::memory_order_release);
    }
    info_.centerFrequency = frequency;
    return true;
}

bool RtlTcpSource::setFrequencyCorrection(double ppm) {
    if (!std::isfinite(ppm) || std::floor(ppm) != ppm || ppm < -200 || ppm > 200) return false;
    const std::lock_guard lock(queueMutex_);
    if (requestedPpm_ != int(ppm)) {
        ready_ = false;
        tune_.discarded+=queue_.readAvailable();tune_.pending=true;tune_.settleMs=-1;
        queue_.reset();++tuneRequest_;
        requestedPpm_ = int(ppm);
    }
    return true;
}

void RtlTcpSource::receive() {
    if (stopRequested_.load(std::memory_order_acquire)) return;
    QEventLoop loop;
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.setReadBufferSize(kSocketBufferBytes);
    QTimer watchdog;
    QElapsedTimer sinceStart, lastIq, settling;
    sinceStart.start();
    lastIq.start();
    bool handshaken = false;
    std::uint32_t sentFrequency = 0;
    std::optional<int> sentPpm;
    qint64 pending = 0;
    std::uint64_t sentRequest=0;
    bool pendingValid=false;
    constexpr std::size_t kChunkBytes = 16384;
    std::array<std::uint8_t, kChunkBytes> raw{};
    std::array<cf32, kChunkBytes / 2> decoded{};

    const auto finish = [&](const QString& message) {
        if (!stopRequested_.load(std::memory_order_acquire) && !failed_.load(std::memory_order_acquire))
            fail(message.toStdString());
        loop.quit();
    };
    const auto send = [&](Command command, quint32 value) {
        constexpr qint64 kCommandBytes = 5;
        std::array<char, kCommandBytes> bytes{static_cast<char>(command)};
        qToBigEndian(value, bytes.data() + 1);
        if (socket.bytesToWrite() > kMaxPendingCommands || socket.write(bytes.data(), kCommandBytes) != kCommandBytes) {
            finish(QStringLiteral("无法向 RTL-TCP 服务器发送调谐参数"));
            return false;
        }
        return true;
    };
    const auto updateTuning = [&] {
        const auto request=tuneRequest_.load();
        const int ppm = requestedPpm_.load();
        if (sentPpm != ppm) {
            if (!send(Ppm, static_cast<quint32>(ppm))) return;
            sentPpm = ppm;
            socket.flush(); settling.start();
        }
        const auto target = requestedFrequency_.load(std::memory_order_acquire);
        if (target!=sentFrequency || request!=sentRequest) {
            if (target!=sentFrequency && !send(Frequency,target)) return;
            sentRequest=request;pendingValid=false;
            sentFrequency = target;
            socket.flush();
            settling.start(); // The protocol cannot confirm the server's exact tune boundary.
        }
    };
    QObject::connect(&socket, &QTcpSocket::connected, &loop, [&] {
        socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
    });
    QObject::connect(&socket, &QTcpSocket::errorOccurred, &loop, [&](QAbstractSocket::SocketError) {
        finish(QStringLiteral("RTL-TCP 连接失败或已断开：%1").arg(socket.errorString()));
    });
    QObject::connect(&socket, &QTcpSocket::readyRead, &loop, [&] {
        if (stopRequested_.load(std::memory_order_acquire) || failed_.load(std::memory_order_acquire)) return;
        if (!handshaken) {
            if (socket.bytesAvailable() < kHeaderBytes) return;
            const auto header = socket.read(kHeaderBytes);
            if (header.size() != kHeaderBytes || !header.startsWith("RTL0")) {
                finish(QStringLiteral("服务器没有返回标准 RTL0 握手，请核对协议和端口"));
                return;
            }
            handshaken = true;
            lastIq.start();
            // rtl_tcp 0x04 decodes these bits as a signed int in librtlsdr.
            // For example, an E4000 can request -10 tenths of a dB.
            if (!send(SampleRate, static_cast<quint32>(settings_.sampleRate))
                || !send(TunerGainMode, settings_.tunerAgc ? 0u : 1u)
                || (!settings_.tunerAgc && !send(Gain, static_cast<quint32>(static_cast<qint32>(settings_.gainTenthsDb))))) return;
            updateTuning();
        }
        while (socket.bytesAvailable() > 0 && !stopRequested_.load(std::memory_order_acquire)) {
            const auto received = socket.read(reinterpret_cast<char*>(raw.data()) + pending,
                                              static_cast<qint64>(raw.size()) - pending);
            if (received <= 0) break;
            const auto available = static_cast<std::size_t>(received + pending);
            const auto pairs = available / 2;
            // Keep an unmatched I byte across TCP reads, including during settling.
            const bool settled=settling.isValid() && settling.elapsed()>=kRetuneSettleMs
                && sentRequest==tuneRequest_.load();
            const auto skip=std::size_t(pending && !pendingValid && pairs>0);
            if (pairs>skip && settled) {
                for (std::size_t i = 0; i < pairs; ++i) {
                    decoded[i] = {(static_cast<float>(raw[2 * i]) - 127.5f) / 128.0f,
                                  (static_cast<float>(raw[2 * i + 1]) - 127.5f) / 128.0f};
                }
                const std::lock_guard lock(queueMutex_);
                if (sentRequest==tuneRequest_ && sentFrequency==requestedFrequency_ && sentPpm==requestedPpm_) {
                    const auto written=queue_.write(decoded.data()+skip,pairs-skip);
                    dropped_.fetch_add(pairs-skip-written,std::memory_order_relaxed);
                    tune_.discarded+=skip;
                    if (written && tune_.pending) {tune_.pending=false;tune_.settleMs=settling.elapsed();}
                    if (written) ready_.store(true,std::memory_order_release);
                } else tune_.discarded+=pairs;
            } else if (pairs) {
                std::lock_guard lock(queueMutex_);tune_.discarded+=pairs;
            }
            if (pairs > 0) lastIq.restart();
            pending = static_cast<qint64>(available % 2);
            if (pending) {raw[0]=raw[available-1];pendingValid=settled;}
        }
    });
    QObject::connect(&watchdog, &QTimer::timeout, &loop, [&] {
        if (stopRequested_.load(std::memory_order_acquire)) { loop.quit(); return; }
        if (!handshaken && sinceStart.elapsed() >= kHandshakeTimeoutMs) {
            finish(QStringLiteral("等待 RTL-TCP 握手超时；请检查服务器地址和端口"));
        } else if (handshaken && lastIq.elapsed() >= kIqTimeoutMs) {
            finish(QStringLiteral("RTL-TCP 已连接，但长时间未收到 IQ 数据"));
        } else if (handshaken) {
            updateTuning();
        }
    });
    watchdog.start(20);
    // Start after entering the event loop so even immediate connect errors can quit it.
    QTimer::singleShot(0, &loop, [&] {
        if (stopRequested_.load(std::memory_order_acquire)) { loop.quit(); return; }
        socket.connectToHost(QString::fromStdString(settings_.host), static_cast<quint16>(settings_.port));
    });
    loop.exec();
    QObject::disconnect(&socket, nullptr, &loop, nullptr);
    socket.abort();
}

} // namespace sdrx
