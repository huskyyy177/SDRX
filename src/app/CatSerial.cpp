#include "app/UiText.h"
#include "app/CatSerial.h"
#include <array>
#include <utility>

namespace sdrx {
CatSerial::CatSerial(CatReceiver receiver, std::function<void(const QString&)> disconnected)
    : receiver_(std::move(receiver)), disconnected_(std::move(disconnected)) {
    timer_.setInterval(25);
    QObject::connect(&timer_, &QTimer::timeout, &timer_, [this] { poll(); });
}
CatSerial::~CatSerial() { close(); }

QStringList CatSerial::availablePorts() { return SerialPort::availablePorts(); }
bool CatSerial::open(const QString& port, QString& error) {
    close();
    if (!port_.open(port, 19200, error)) return false;
    timer_.start();
    return true;
}
void CatSerial::close() {
    timer_.stop();
    port_.close();
    protocol_.reset();
    output_.clear();
}
void CatSerial::poll() {
    if (!connected()) return;
    std::array<char, 96> input;
    QString error;
    int received = port_.read(input, error);
    if (received >= 0) {
        output_ += protocol_.receive(QByteArrayView(input.data(), received), receiver_);
        if (output_.size() > 4096) error = uiText("CAT 串口发送队列已满");
        else if (!output_.isEmpty()) {
            const int sent = port_.write(QByteArrayView(output_).first(std::min<qsizetype>(64, output_.size())), error);
            if (sent > 0) output_.remove(0, sent);
        }
    }
    if (!error.isEmpty()) { close(); disconnected_(error); }
}
} // namespace sdrx
