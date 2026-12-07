#pragma once
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QObject>

namespace sdrx {
class StationInstruments final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
public:
    StationInstruments();
    QString status() const { return status_; }
    bool busy() const { return working_; }
    Q_INVOKABLE void visa(const QString& resource,const QString& command);
    Q_INVOKABLE void lime(const QString& port,int filter,bool notch,int attenuation,bool apply);
    Q_INVOKABLE void outlet(const QString& address,int id,const QString& action);
signals:
    void changed();
private:
    void done(QString message);
    QFutureWatcher<QString> job_;
    QNetworkAccessManager http_;
    bool working_=false;
    QString status_;
};
}
