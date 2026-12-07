#include "radio/Rotator.h"
#include <QRegularExpression>
#include <QUrl>
#include <array>
#include <cmath>

namespace sdrx::radio {
namespace {
QByteArray spidCommand(char opcode) {
    QByteArray packet(13, '\0');
    packet.front() = 'W';
    packet[11] = opcode;
    packet.back() = ' ';
    return packet;
}
int decimalField(const QByteArray& reply, int offset) {
    int value = 0;
    for (int i=offset; i<offset+4; ++i) {
        unsigned digit = quint8(reply[i]);
        if (digit >= '0' && digit <= '9') digit -= '0';
        if (digit > 9) return -1;
        value = value*10 + int(digit);
    }
    return value;
}
QByteArray digits(int value, int width) { return QByteArray::number(value).rightJustified(width, '0'); }
}
Rotator::Rotator() {
    timer_.setInterval(40);
    tcp_.setReadBufferSize(4096);
    connect(&timer_, &QTimer::timeout, this, &Rotator::poll);
    connect(&tcp_, &QTcpSocket::readyRead, this, [this]{ receive(tcp_.readAll()); });
    connect(&tcp_, &QTcpSocket::errorOccurred, this, [this]{ if (active()) shutdown(tcp_.errorString()); });
    connect(&tcp_, &QTcpSocket::disconnected, this, [this]{ if (active()) shutdown(QStringLiteral("云台已断开")); });
}
Rotator::~Rotator() { disconnectDevice(); }
void Rotator::shutdown(QString message) {
    timer_.stop();
    positioned_ = moving_ = false;
    tcp_.abort();
    serial_.close();
    netAz_.reset();
    input_.clear();
    azScale_ = elScale_ = 0;
    status_ = std::move(message);
    emit changed();
}
void Rotator::disconnectDevice() {
    if (moving_) stopMotion();
    shutdown(QStringLiteral("未连接"));
}
bool Rotator::connectDevice(const QString& protocol, const QString& address, int baud) {
    disconnectDevice();
    if (protocol == "rotctld") protocol_ = Protocol::Net;
    else if (protocol == "gs232") protocol_ = Protocol::Yaesu;
    else if (protocol == "spid") protocol_ = Protocol::Spid;
    else { shutdown(QStringLiteral("未知云台协议")); return false; }
    const QString endpoint = address.trimmed();
    const bool tcp = protocol_ == Protocol::Net || endpoint.startsWith("tcp://");
    QUrl url;
    if (tcp) {
        url = QUrl(endpoint.startsWith("tcp://") ? endpoint : "tcp://" + endpoint);
        if (!url.isValid() || url.host().isEmpty() || url.port() < 1 || !url.path().isEmpty() || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()) {
            shutdown(QStringLiteral("请输入主机和端口")); return false;
        }
    } else {
        QString error;
        if (baud < 300 || baud > 115200) { shutdown(QStringLiteral("波特率无效")); return false; }
        if (!serial_.open(endpoint.toUpper(), unsigned(baud), error)) { shutdown(error); return false; }
    }
    clock_.start();
    lastReport_ = nextPoll_ = 0;
    status_ = QStringLiteral("等待云台位置");
    timer_.start();
    if (tcp) tcp_.connectToHost(url.host(), quint16(url.port()));
    emit changed();
    return active();
}
bool Rotator::send(const QByteArray& bytes) {
    if (serial_.connected()) {
        QString error;
        auto n = serial_.write(bytes, error);
        if (n == bytes.size()) return true;
        shutdown(error.isEmpty() ? QStringLiteral("云台串口写入不完整") : error);
    } else if (tcp_.state() == QAbstractSocket::ConnectedState) {
        if (tcp_.bytesToWrite() < 4096 && tcp_.write(bytes) == bytes.size()) { tcp_.flush(); return true; }
        shutdown(QStringLiteral("云台网络写入失败"));
    }
    return false;
}
QByteArray Rotator::command(char net, char serial, char binary) const {
    if (protocol_ == Protocol::Spid) return spidCommand(binary);
    if (protocol_ == Protocol::Net) return QByteArray(1, net) + '\n';
    return QByteArray(1, serial) + '\r';
}
void Rotator::poll() {
    if (serial_.connected()) {
        std::array<char,256> bytes;
        QString error;
        int n = serial_.read(bytes, error);
        if (n < 0) { shutdown(error); return; }
        if (n) receive(QByteArray(bytes.data(), n));
    }
    if (!active()) return;
    const qint64 now = clock_.elapsed();
    if (now - lastReport_ > 5000) { shutdown(QStringLiteral("云台位置回报超时")); return; }
    if (now < nextPoll_ || (!serial_.connected() && tcp_.state() != QAbstractSocket::ConnectedState)) return;
    nextPoll_ = now + 1000;
    send(protocol_ == Protocol::Yaesu ? QByteArrayLiteral("C2\r") : command('p', 'C', 0x1f));
}
void Rotator::position(double az, double el) {
    if (!(az >= -360 && az <= 720 && el >= -180 && el <= 180)) return;
    lastReport_ = clock_.elapsed();
    positioned_ = true;
    status_ = QStringLiteral("已连接");
    az_ = az;
    el_ = el;
    emit changed();
}
void Rotator::receive(QByteArray bytes) {
    if (!active()) return;
    input_ += bytes;
    if (input_.size() > 4096) { shutdown(QStringLiteral("云台回报过长")); return; }
    if (protocol_ == Protocol::Spid) {
        while (input_.size() >= 12) {
            const auto start = input_.indexOf('W');
            if (start < 0) { input_.clear(); return; }
            input_.remove(0, start);
            if (input_.size() < 12) break;
            if (input_[11] != ' ') { input_.remove(0, 1); continue; }
            const int h = decimalField(input_, 1), v = decimalField(input_, 6);
            const int ph = quint8(input_[5]), pv = quint8(input_[10]);
            input_.remove(0, 12);
            if (h < 0 || v < 0 || !ph || !pv || h > 10800 || v < 1800 || v > 5400) continue;
            azScale_ = ph;
            elScale_ = pv;
            position(h / 10. - 360, v / 10. - 360);
        }
        return;
    }
    input_.replace('\r','\n');
    qsizetype end;
    while ((end = input_.indexOf('\n')) >= 0) {
        const auto line = input_.first(end).trimmed();
        input_.remove(0, end+1);
        if (line.isEmpty()) continue;
        if (protocol_ == Protocol::Net) {
            if (line.startsWith("RPRT ")) {
                if (line != "RPRT 0") { shutdown(QStringLiteral("云台返回 %1").arg(QString::fromLatin1(line))); return; }
                continue;
            }
            bool ok = false;
            const double value = line.toDouble(&ok);
            if (!ok || !std::isfinite(value)) { netAz_.reset(); continue; }
            if (!netAz_) netAz_ = value;
            else { const double az = *netAz_; netAz_.reset(); position(az, value); }
        } else {
            // GS-232A and GS-232B report the same angles with different labels.
            static const QRegularExpression labeled(QStringLiteral("^AZ=([+-]?\\d+)\\s+EL=([+-]?\\d+)$"));
            static const QRegularExpression legacy(QStringLiteral("^\\+0(\\d{3})\\+0(\\d{3})$"));
            auto match = labeled.match(QString::fromLatin1(line));
            if (!match.hasMatch()) match = legacy.match(QString::fromLatin1(line));
            if (match.hasMatch()) position(match.captured(1).toDouble(), match.captured(2).toDouble());
        }
    }
}
bool Rotator::point(double az, double el) {
    if (!ready() || !(az >= 0 && az <= 360 && el >= 0 && el <= 180)) return false;
    QByteArray bytes;
    switch (protocol_) {
    case Protocol::Net:
        bytes = "P " + QByteArray::number(az,'f',2) + ' ' + QByteArray::number(el,'f',2) + '\n';
        break;
    case Protocol::Yaesu:
        bytes = "W" + digits(qRound(az),3) + ' ' + digits(qRound(el),3) + '\r';
        break;
    case Protocol::Spid: {
        const int h = qRound((az+360)*azScale_), v = qRound((el+360)*elScale_);
        if (h > 9999 || v > 9999) return false;
        bytes = spidCommand(0x2f);
        bytes.replace(1,4,digits(h,4)); bytes[5] = char(azScale_);
        bytes.replace(6,4,digits(v,4)); bytes[10] = char(elScale_);
        break;
    }
    }
    moving_ = send(bytes);
    return moving_;
}
void Rotator::stopMotion() {
    if (active()) send(command('S','S',0x0f));
    moving_ = false;
}
} // namespace sdrx::radio
