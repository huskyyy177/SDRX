#pragma once
#include <QElapsedTimer>
#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <functional>
#include <optional>

namespace sdrx {
struct RigReceiver {
    std::function<int()> active;
    std::function<QByteArray(const QByteArray&)> sharpQuery;
    std::function<bool(int)> select;
    std::function<qint64()> frequency;
    std::function<bool(qint64)> tune;
    std::function<QByteArray()> mode;
    std::function<int()> width;
    std::function<bool(QByteArray, int)> setMode;
};
// Line-oriented rigctld receive controls. All sockets and callbacks run on the Qt event loop.
class RigControl : public QObject {
public:
    RigControl(RigReceiver receiver, std::function<void()> changed);
    ~RigControl() override;
    bool listen(quint16 port);
    void connectRig(const QString& host, quint16 port);
    void stop();
    void localChanged();
    bool active() const { return server_.isListening() || client_.state() != QAbstractSocket::UnconnectedState; }
    quint16 port() const { return server_.serverPort(); }
    QString status() const { return status_; }
private:
    enum class Pending { None, Read, Write };
    void accept();
    QByteArray command(QByteArray line);
    void poll();
    void receive();
    void report(QString message);
    RigReceiver rx_;
    std::function<void()> changed_;
    QTcpServer server_;
    QTcpSocket client_;
    QList<QTcpSocket*> peers_;
    QTimer timer_;
    QElapsedTimer deadline_;
    Pending pending_ = Pending::None;
    std::optional<qint64> desired_;
    qint64 observed_ = 0;
    int observedVfo_ = 0;
    bool applying_ = false;
    QString status_;
};
}
