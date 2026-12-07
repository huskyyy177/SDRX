#pragma once

#include <QByteArray>
#include <functional>

namespace sdrx {

struct CatReceiver {
    std::function<qint64(int vfo)> frequency;
    std::function<bool(int vfo, qint64 hz)> tune;
    std::function<char()> mode;
    std::function<bool(char)> setMode;
    std::function<int()> activeVfo;
    std::function<bool(int)> setActiveVfo;
};

// The serial stream may split or combine commands across reads.
class CatProtocol {
public:
    QByteArray receive(QByteArrayView bytes, const CatReceiver& receiver);
    void reset() { command_.clear(); overflow_ = false; }

private:
    static QByteArray respond(const QByteArray& command, const CatReceiver& receiver);
    QByteArray command_;
    bool overflow_ = false;
};

inline QByteArray CatProtocol::receive(QByteArrayView bytes, const CatReceiver& receiver) {
    QByteArray reply;
    for (const char byte : bytes) {
        if (byte == ';') {
            if (overflow_) reply += "?;";
            else if (!command_.isEmpty()) reply += respond(command_, receiver);
            reset();
        } else if (command_.isEmpty() && (byte == '\r' || byte == '\n')) {
            continue;
        } else if (command_.size() < 32 && byte >= 32 && byte <= 126 && !overflow_) {
            command_ += byte;
        } else overflow_ = true;
    }
    return reply;
}

inline QByteArray CatProtocol::respond(const QByteArray& command, const CatReceiver& receiver) {
    const auto code = command.left(2);
    const auto data = command.mid(2);
    const auto digits = [](qint64 hz) { return QByteArray::number(hz).rightJustified(11, '0'); };
    if (code == "FA" || code == "FB") {
        const int vfo = code == "FB" ? 1 : 0;
        if (data.isEmpty()) return code + digits(receiver.frequency(vfo)) + ';';
        if (data.size() != 11) return "?;";
        qint64 hz = 0;
        for (const auto digit : data) {
            if (digit < '0' || digit > '9') return "?;";
            hz = hz * 10 + digit - '0';
        }
        return hz >= 1 && hz < 10'000'000'000LL && receiver.tune(vfo, hz) ? "" : "?;";
    }
    if (code == "MD") {
        if (data.isEmpty()) return QByteArray("MD") + receiver.mode() + ';';
        return data.size() == 1 && receiver.setMode(data.front()) ? "" : "?;";
    }
    if (code == "FR") {
        if (data.isEmpty()) return QByteArray("FR") + char('0' + receiver.activeVfo()) + ';';
        return (data == "0" || data == "1") && receiver.setActiveVfo(data.front() - '0') ? "" : "?;";
    }
    if (command == "IF") return QByteArray("IF") + digits(receiver.frequency(receiver.activeVfo()))
        + "     00000000000" + receiver.mode() + char('0' + receiver.activeVfo()) + "00000 ;";
    if (command == "ID") return "ID019;";
    if (command == "AI") return "AI0;";
    if (command == "AI0") return {};
    if (command == "CB") return "CB0;";
    if (command == "TB") return "TB0;";
    return "?;";
}

} // namespace sdrx
