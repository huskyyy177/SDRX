#include "app/UiText.h"
#include "app/RigControl.h"
#include "core/Vfo.h"
#include <QHostAddress>
#include <QScopedValueRollback>
#include <cmath>

namespace sdrx {
namespace {
constexpr int maxLine = 1024;
std::optional<qint64> parseFrequency(const QByteArray& text) {
    bool ok = false;
    const double hz = text.toDouble(&ok);
    if (!ok || !std::isfinite(hz) || hz < 1 || hz > 9999999999.0) return {};
    return qRound64(hz);
}
QByteArray capabilities() {
    // NET rigctl backend's version-0 capability record: RX ranges, empty TX list,
    // tuning steps, filter widths, then the twelve function/level/parameter lists.
    QByteArray result("0\n2\n1\n1 9999999999 0x6f -1 -1 3 0\n0 0 0 0 0 0 0\n0 0 0 0 0 0 0\n");
    result += "0x6f 1\n0 0\n0x1 10000\n0x2 500\n0xc 2700\n0x20 12500\n0x40 180000\n0 0\n";
    result += QByteArray("0\n").repeated(12);
    return result;
}
}
RigControl::RigControl(RigReceiver receiver, std::function<void()> changed)
    : rx_(std::move(receiver)), changed_(std::move(changed)) {
    connect(&server_, &QTcpServer::newConnection, this, &RigControl::accept);
    client_.setReadBufferSize(maxLine * 4);
    timer_.setInterval(250);
    connect(&timer_, &QTimer::timeout, this, &RigControl::poll);
    connect(&client_, &QTcpSocket::connected, this, [this] {
        observed_ = rx_.frequency(); observedVfo_ = rx_.active();
        report("已连接 rigctld · 双向同步接收频率");
        timer_.start(); poll();
    });
    connect(&client_, &QTcpSocket::readyRead, this, &RigControl::receive);
    connect(&client_, &QTcpSocket::errorOccurred, this, [this] { report(client_.errorString()); });
    connect(&client_, &QTcpSocket::disconnected, this, [this] {
        timer_.stop(); desired_.reset(); pending_ = Pending::None;
        report("rigctld 已断开 · " + client_.errorString());
    });
}
RigControl::~RigControl() {
    changed_ = {}; stop();
}
void RigControl::report(QString message) {
    if (message == status_) return;
    status_ = std::move(message);
    if (changed_) changed_();
}
void RigControl::stop() {
    timer_.stop(); server_.close();
    for (auto* peer : std::exchange(peers_, {})) {
        peer->disconnect(this); peer->abort(); peer->deleteLater();
    }
    client_.abort(); pending_ = Pending::None; desired_.reset();
    report("已关闭");
}
bool RigControl::listen(quint16 port) {
    stop();
    if (!server_.listen(QHostAddress::LocalHost, port)) { report(server_.errorString()); return false; }
    report(uiText("正在监听 127.0.0.1:%1").arg(server_.serverPort()));
    return true;
}
void RigControl::connectRig(const QString& host, quint16 port) {
    stop();
    client_.connectToHost(host, port);
    report(uiText("正在连接 %1:%2").arg(host).arg(port));
}
void RigControl::accept() {
    while (auto* socket = server_.nextPendingConnection()) {
        if (peers_.size() >= 8) { socket->abort(); socket->deleteLater(); continue; }
        peers_.append(socket); socket->setReadBufferSize(4096);
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] { peers_.removeOne(socket); socket->deleteLater(); });
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            while (socket->canReadLine()) {
                auto line = socket->readLine(maxLine + 1);
                if (!line.endsWith('\n') || socket->bytesToWrite() > 65536) { socket->abort(); return; }
                line = line.trimmed();
                if (line == "q" || line == "\\quit") { socket->disconnectFromHost(); return; }
                socket->write(command(line));
            }
            if (socket->bytesAvailable() >= maxLine) socket->abort();
        });
    }
}
QByteArray RigControl::command(QByteArray line) {
    if (line.isEmpty()) return "RPRT -1\n";
    const bool extended = QByteArray("+;|,").contains(line.front());
    const char delim = extended && line.front() != '+' ? line.front() : '\n';
    if (extended) line.remove(0, 1);
    auto args = line.simplified().split(' ');
    auto op = args.takeFirst();
    if (op.startsWith('\\')) op.remove(0, 1);
    if (rx_.sharpQuery && args.empty() && op.startsWith("sdrx_")) {
        const auto result=rx_.sharpQuery(op);
        if (!result.isEmpty()) return result+'\n';
    }
    if (op == "chk_vfo") return "CHKVFO 0\n";
    if (op == "dump_state") return capabilities();
    // Hamlib NET reads a second status line for its lock-mode extension, even in short mode.
    if (op == "get_lock_mode" && args.empty() && !extended) return "0\nRPRT 0\n";
    QByteArray name, values;
    int rc = -1;
    auto value = [&](QByteArray key, QByteArray data) {
        if (extended) values += key + ": ";
        values += data + delim;
    };
    if (op == "f" || op == "get_freq") {
        name = "get_freq";
        if (args.empty()) { value("Frequency", QByteArray::number(rx_.frequency())); rc = 0; }
    } else if (op == "F" || op == "set_freq") {
        name = "set_freq";
        if (args.size() == 1) if (const auto hz = parseFrequency(args.front())) rc = rx_.tune(*hz) ? 0 : -1;
    } else if (op == "m" || op == "get_mode") {
        name = "get_mode";
        if (args.empty()) { value("Mode", rx_.mode()); value("Passband", QByteArray::number(rx_.width())); rc = 0; }
    } else if (op == "M" || op == "set_mode") {
        name = "set_mode";
        if (args.size() == 2) {
            bool ok; const int width = args[1].toInt(&ok);
            if (ok && width >= 0) rc = rx_.setMode(args[0], width) ? 0 : -1;
        }
    } else if (op == "v" || op == "get_vfo") {
        name = "get_vfo";
        if (args.empty()) { value("VFO", "VFO" + QByteArray::fromStdString(vfoName(rx_.active()))); rc = 0; }
    } else if (op == "V" || op == "set_vfo") {
        name = "set_vfo";
        if (args.size() == 1 && args[0].startsWith("VFO")) rc = rx_.select(vfoId(args[0].mid(3).toStdString())) ? 0 : -1;
    } else if (op == "t" || op == "get_ptt") {
        name = "get_ptt"; if (args.empty()) { value("PTT", "0"); rc = 0; }
    } else if (op == "get_powerstat") {
        name = op; if (args.empty()) { value("Power Status", "1"); rc = 0; }
    } else { name = op; rc = -11; } // RIG_ENAVAIL
    const auto result = "RPRT " + QByteArray::number(rc) + '\n';
    if (!extended) return rc || values.isEmpty() ? result : values;
    return name + ':' + (args.empty() ? QByteArray{} : ' ' + args.join(' ')) + delim + values + result;
}
void RigControl::localChanged() {
    if (applying_ || client_.state() != QAbstractSocket::ConnectedState) return;
    const auto local = rx_.frequency();
    const int id = rx_.active();
    if (local == observed_ && id == observedVfo_) return;
    observed_ = local; observedVfo_ = id; desired_ = local;
    poll();
}
void RigControl::poll() {
    if (client_.state() != QAbstractSocket::ConnectedState) return;
    if (pending_ != Pending::None) {
        if (deadline_.elapsed() > 3000) { stop(); report("rigctld 响应超时"); }
        return;
    }
    if (desired_) {
        pending_ = Pending::Write;
        client_.write("F " + QByteArray::number(*desired_) + '\n'); desired_.reset();
    } else { pending_ = Pending::Read; client_.write("f\n"); }
    deadline_.restart();
}
void RigControl::receive() {
    while (client_.canReadLine()) {
        const auto bytes = client_.readLine(maxLine + 1);
        if (!bytes.endsWith('\n')) { stop(); report("rigctld 回复过长"); return; }
        const auto line = bytes.trimmed();
        const auto pending = std::exchange(pending_, Pending::None);
        if (pending == Pending::Read) {
            const auto hz = parseFrequency(line);
            if (!hz) { stop(); report("rigctld 频率查询失败 · " + QString::fromLatin1(line)); return; }
            if (!desired_ && *hz != rx_.frequency()) {
                QScopedValueRollback guard(applying_, true);
                if (!rx_.tune(*hz)) report("外部频率超出当前信号源可调范围");
                observed_ = rx_.frequency();
            }
        } else if (pending == Pending::Write && line != "RPRT 0") {
            report("外部电台拒绝调谐 · " + QString::fromLatin1(line));
        }
        if (desired_) poll();
    }
    if (client_.bytesAvailable() >= maxLine) { stop(); report("rigctld 回复过长"); }
}
}
