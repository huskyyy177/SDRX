#pragma once
#include <QTcpSocket>
#include <QTimer>
#include <QVariantList>

namespace sdrx::radio {
class AprsNetwork final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QStringList messages READ messages NOTIFY changed)
    Q_PROPERTY(QVariantList targets READ targets NOTIFY changed)
public:
    AprsNetwork();
    Q_INVOKABLE void open(const QString& server,const QString& login,double latitude,double longitude,int radius);
    Q_INVOKABLE void close();
    bool active() const {return socket_.state()!=QAbstractSocket::UnconnectedState;}
    const QString& status() const {return status_;}
    const QStringList& messages() const {return messages_;}
    const QVariantList& targets() const {return targets_;}
signals:
    void changed();
private:
    void receive();
    void packet(const QByteArray& line);
    QTcpSocket socket_;
    QTimer refresh_,timeout_;
    QString status_;
    QByteArray loginLine_;
    QStringList messages_;
    QVariantList targets_;
};
}
