#pragma once
#include "core/SerialPort.h"
#include <QElapsedTimer>
#include <QTcpSocket>
#include <QTimer>
#include <optional>

namespace sdrx::radio {
class Rotator final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(double azimuth READ azimuth NOTIFY changed)
    Q_PROPERTY(double elevation READ elevation NOTIFY changed)
public:
    Rotator();
    ~Rotator() override;
    bool active() const { return timer_.isActive(); }
    bool ready() const { return positioned_; }
    QString status() const { return status_; }
    double azimuth() const { return az_; }
    double elevation() const { return el_; }
    Q_INVOKABLE bool connectDevice(const QString& protocol, const QString& address, int baud);
    Q_INVOKABLE void disconnectDevice();
    Q_INVOKABLE bool point(double azimuth, double elevation);
    Q_INVOKABLE void stopMotion();
signals:
    void changed();
private:
    enum class Protocol { Net, Yaesu, Spid };
    void poll();
    void receive(QByteArray bytes);
    void position(double az, double el);
    void shutdown(QString message);
    bool send(const QByteArray& bytes);
    QByteArray command(char net, char serial, char binary) const;
    Protocol protocol_ = Protocol::Net;
    SerialPort serial_;
    QTcpSocket tcp_;
    QTimer timer_;
    QElapsedTimer clock_;
    qint64 lastReport_ = 0, nextPoll_ = 0;
    QByteArray input_;
    std::optional<double> netAz_;
    QString status_ = QStringLiteral("未连接");
    bool positioned_ = false, moving_ = false;
    double az_ = 0, el_ = 0;
    int azScale_ = 0, elScale_ = 0;
};
}
