#pragma once
#include <QByteArrayView>
#include <QStringList>
#include <span>

namespace sdrx {
// Exclusive, polled Windows COM port. Reads are immediate, writes have a bounded timeout.
class SerialPort {
public:
    SerialPort() = default;
    ~SerialPort() { close(); }
    SerialPort(const SerialPort&) = delete;
    SerialPort& operator=(const SerialPort&) = delete;
    static QStringList availablePorts();
    bool open(const QString& port, unsigned baud, QString& error);
    void close();
    bool connected() const { return handle_ != nullptr; }
    int paddleContacts() const; // CTS / DSR bits, -1 on disconnect.
    int read(std::span<char> dst, QString& error);
    int write(QByteArrayView data, QString& error);
private:
    void* handle_ = nullptr;
};
}
