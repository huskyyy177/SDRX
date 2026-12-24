// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/NetworkCheck.h"

#include <QSslSocket>
#include <QTime>
#include <utility>

namespace sdrx {
namespace {
NetworkCheck::State failure(QAbstractSocket::SocketError error) {
    switch (error) {
    case QAbstractSocket::HostNotFoundError: return NetworkCheck::DnsError;
    case QAbstractSocket::SslHandshakeFailedError:
    case QAbstractSocket::SslInternalError:
    case QAbstractSocket::SslInvalidUserDataError: return NetworkCheck::TlsError;
    case QAbstractSocket::ConnectionRefusedError: return NetworkCheck::Refused;
    case QAbstractSocket::SocketTimeoutError: return NetworkCheck::TimedOut;
    case QAbstractSocket::ProxyAuthenticationRequiredError:
    case QAbstractSocket::ProxyConnectionRefusedError:
    case QAbstractSocket::ProxyConnectionClosedError:
    case QAbstractSocket::ProxyConnectionTimeoutError:
    case QAbstractSocket::ProxyNotFoundError:
    case QAbstractSocket::ProxyProtocolError: return NetworkCheck::ProxyError;
    default: return NetworkCheck::Failed;
    }
}
}

NetworkCheck::NetworkCheck(QObject* parent) : QAbstractListModel(parent), entries_{
    {"EiBi", "www.eibispace.de"},
    {"SkyWave", "raw.githubusercontent.com"},
    {"OurAirports", "davidmegginson.github.io"},
    {"Hearham", "hearham.com"},
    {"OpenStreetMap", "tile.openstreetmap.org"},
    {"SatNOGS", "db.satnogs.org"},
    {"SatChecker", "satchecker.cps.iau.org"},
    {"adsbdb", "api.adsbdb.com"},
    {"Digitraffic", "meri.digitraffic.fi"}
} {
    deadline_.setSingleShot(true);
    deadline_.setTimerType(Qt::PreciseTimer);
    connect(&deadline_, &QTimer::timeout, this, [this] { finishPending(TimedOut); });
}

QHash<int, QByteArray> NetworkCheck::roleNames() const {
    return {{Provider,"provider"}, {Host,"host"}, {Status,"status"}, {ElapsedMs,"elapsedMs"}, {Detail,"detail"}};
}

QVariant NetworkCheck::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= total()) return {};
    const auto& entry = entries_[index.row()];
    switch (role) {
    case Provider: return entry.provider;
    case Host: return entry.host;
    case Status: return int(entry.state);
    case ElapsedMs: return entry.elapsedMs;
    case Detail: return entry.detail;
    default: return {};
    }
}

void NetworkCheck::start() {
    if (pending_) return;
    cancelled_ = false;
    checkedAt_.clear();
    reachable_ = 0;
    pending_ = total();
    for (auto& entry : entries_) {
        entry.state = Connecting;
        entry.elapsedMs = -1;
        entry.detail.clear();
    }
    deadline_.start(8000);
    emit dataChanged(index(0), index(total() - 1));
    emit progressChanged();
    const bool tlsAvailable = QSslSocket::supportsSsl();
    for (int row = 0; row < total(); ++row) {
        auto& entry = entries_[row];
        if (entry.state != Connecting) continue;
        entry.clock.start();
        if (!tlsAvailable) {
            finish(row, TlsError, QStringLiteral("TLS backend unavailable"));
            continue;
        }
        auto* socket = entry.socket = new QSslSocket(this);
        socket->setPeerVerifyMode(QSslSocket::VerifyPeer);
        connect(socket, &QSslSocket::encrypted, this, [this, row] { finish(row, Reachable); });
        connect(socket, &QSslSocket::errorOccurred, this, [this, socket, row](auto error) {
            finish(row, failure(error), socket->errorString());
        });
        // Verify the peer certificate and host, then stop before sending HTTP.
        socket->connectToHostEncrypted(entry.host, 443);
    }
}

void NetworkCheck::finish(int row, State state, const QString& detail) {
    auto& entry = entries_[row];
    if (entry.state != Connecting) return;
    entry.state = state;
    entry.detail = detail;
    if (state != Cancelled) entry.elapsedMs = int(entry.clock.elapsed());
    if (auto* socket = std::exchange(entry.socket, nullptr)) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
    if (state == Reachable) ++reachable_;
    if (--pending_ == 0) {
        deadline_.stop();
        checkedAt_ = QTime::currentTime().toString("HH:mm:ss");
    }
    emit dataChanged(index(row), index(row), {Status, ElapsedMs, Detail});
    emit progressChanged();
}

void NetworkCheck::finishPending(State state) {
    for (int row = 0; row < total(); ++row)
        if (entries_[row].state == Connecting) finish(row, state);
}

void NetworkCheck::cancel() {
    if (!pending_) return;
    cancelled_ = true;
    finishPending(Cancelled);
}
} // namespace sdrx
