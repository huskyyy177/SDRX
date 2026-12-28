#pragma once

#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

class QNetworkAccessManager;

namespace sdrx {
class NearbyStations final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList geoMarkers READ geoMarkers NOTIFY labelsChanged)
    Q_PROPERTY(QVariantMap view READ view NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
public:
    explicit NearbyStations(const QString& directory, QObject* parent);
    QVariantList geoMarkers() const;
    QVariantList labels(double lowHz, double highHz) const;
    QVariantMap view() const { return view_; }
    bool busy() const { return busy_; }
    QString status() const { return status_; }
    Q_INVOKABLE void select(const QString& provider, double latitude, double longitude, int radiusKm, bool refresh);
    Q_INVOKABLE void clear();
    Q_INVOKABLE void cancelDownload();
signals:
    void changed();
    void labelsChanged();
private:
    struct Request;
    void finish(const std::shared_ptr<Request>& request);
    void fail(const QString& error);
    QString directory_, status_;
    QVariantMap view_;
    QVariantList markers_;
    bool busy_ = false;
    QPointer<QNetworkAccessManager> network_;
};
}
