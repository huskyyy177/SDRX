#pragma once

#include "app/CatProtocol.h"
#include "core/SerialPort.h"
#include <QStringList>
#include <QTimer>

namespace sdrx {

class CatSerial {
public:
    CatSerial(CatReceiver receiver, std::function<void(const QString&)> disconnected);
    ~CatSerial();
    static QStringList availablePorts();
    bool open(const QString& port, QString& error);
    void close();
    bool connected() const { return port_.connected(); }

private:
    void poll();
    QTimer timer_;
    CatReceiver receiver_;
    std::function<void(const QString&)> disconnected_;
    CatProtocol protocol_;
    QByteArray output_;
    SerialPort port_;
};

} // namespace sdrx
