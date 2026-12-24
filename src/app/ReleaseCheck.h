// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QTimer>
#include <QUrl>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

namespace sdrx {

// Shared by all receiver windows. Only check() creates a network request.
class ReleaseCheck final : public QObject {
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY changed)
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString latest READ latest NOTIFY changed)
    Q_PROPERTY(QString notes READ notes NOTIFY changed)
    Q_PROPERTY(QString published READ published NOTIFY changed)
    Q_PROPERTY(QString checkedAt READ checkedAt NOTIFY changed)
    Q_PROPERTY(QUrl releaseUrl READ releaseUrl NOTIFY changed)
    Q_PROPERTY(QUrl portableUrl READ portableUrl NOTIFY changed)
    Q_PROPERTY(double portableMiB READ portableMiB NOTIFY changed)
public:
    enum State { Idle, Checking, Available, Current, Ahead, Cancelled, NoRelease,
                 RateLimited, Offline, Timeout, TlsError, InvalidResponse };
    Q_ENUM(State)
    explicit ReleaseCheck(QObject* parent=nullptr);
    ~ReleaseCheck() override;
    State state() const {return state_;}
    QString currentVersion() const;
    QString latest() const {return latest_;}
    QString notes() const {return notes_;}
    QString published() const {return published_;}
    QString checkedAt() const {return checkedAt_;}
    QUrl releaseUrl() const;
    QUrl portableUrl() const {return portable_;}
    double portableMiB() const {return sizeMiB_;}
    Q_INVOKABLE void check();
    Q_INVOKABLE void cancel();

signals:
    void changed();

private:
    friend struct ReleaseCheckTest;
    void request(bool web);
    void done(State result);
    void cleanup();
    void handleReply(bool web);
    State readRelease(const QByteArray& data);
    State compare(const QString& tag);
    State readLocation(const QUrl& url);
    std::unique_ptr<QNetworkAccessManager> network_;
    QNetworkReply* reply_=nullptr;
    QTimer deadline_;
    State state_=Idle,apiError_=Offline;
    QString latest_,notes_,published_,checkedAt_;
    QUrl page_,portable_;
    double sizeMiB_=0;
};
} // namespace sdrx
