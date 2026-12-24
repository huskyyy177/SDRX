// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QTimer>

class QSslSocket;

namespace sdrx {

// A manual check of public data providers. No receiver state, identifiers,
// user-configured addresses or application queries enter these connections.
class NetworkCheck : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int total READ total CONSTANT)
    Q_PROPERTY(int pending READ pending NOTIFY progressChanged)
    Q_PROPERTY(int reachable READ reachable NOTIFY progressChanged)
    Q_PROPERTY(QString checkedAt READ checkedAt NOTIFY progressChanged)
    Q_PROPERTY(bool cancelled READ cancelled NOTIFY progressChanged)
public:
    enum State { Idle, Connecting, Reachable, DnsError, TlsError, Refused, ProxyError, TimedOut, Failed, Cancelled };
    Q_ENUM(State)
    enum Role { Provider = Qt::UserRole + 1, Host, Status, ElapsedMs, Detail };
    explicit NetworkCheck(QObject* parent = nullptr);
    int total() const { return int(entries_.size()); }
    int pending() const { return pending_; }
    int reachable() const { return reachable_; }
    QString checkedAt() const { return checkedAt_; }
    bool cancelled() const { return cancelled_; }
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : total(); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    Q_INVOKABLE void start();
    Q_INVOKABLE void cancel();

signals:
    void progressChanged();

private:
    struct Entry {
        QString provider, host;
        State state = Idle;
        int elapsedMs = -1;
        QString detail;
        QSslSocket* socket = nullptr;
        QElapsedTimer clock;
    };
    void finish(int row, State state, const QString& detail = {});
    void finishPending(State state);
    QList<Entry> entries_;
    QTimer deadline_;
    int pending_ = 0, reachable_ = 0;
    bool cancelled_ = false;
    QString checkedAt_;
};

} // namespace sdrx
