#pragma once
#include "ui/RasterTiles.h"
#include <QImage>
#include <QQuickPaintedItem>
#include <QVariantList>
#include <QVector3D>
#include <QUrl>
#include <memory>
#include <functional>
#include <atomic>
#include <QNetworkAccessManager>
#include <QNetworkReply>

namespace sdrx {
// Geographic coordinates are degrees east/north. Both the basemap and its
// live overlay use the same logical-pixel projection, including the horizon.
class EarthSurface : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(bool globe MEMBER globe_ NOTIFY viewChanged)
    Q_PROPERTY(double longitude MEMBER longitude_ NOTIFY viewChanged)
    Q_PROPERTY(double latitude MEMBER latitude_ NOTIFY viewChanged)
    Q_PROPERTY(double zoom MEMBER zoom_ NOTIFY viewChanged)
public:
    explicit EarthSurface(QQuickItem* parent = nullptr);
    Q_PROPERTY(QString tileCredit READ tileCredit NOTIFY tilePackChanged)
    Q_PROPERTY(QVariantList tileCenter READ tileCenter NOTIFY tilePackChanged)
    QString tileCredit() const {return tiles_.credit();}
    QVariantList tileCenter() const {return tiles_.center();}
    Q_PROPERTY(bool streets READ streets WRITE setStreets NOTIFY streetsChanged)
    Q_PROPERTY(QString streetError READ streetError NOTIFY streetErrorChanged)
    Q_PROPERTY(int streetTileCount READ streetTileCount NOTIFY streetTilesChanged)
    int streetTileCount() const { return int(streetTiles_.size()); }
    bool streets() const { return streets_; }
    void setStreets(bool enabled);
    QString streetError() const { return streetError_; }
    Q_INVOKABLE QString openTiles(const QUrl& file);
    Q_INVOKABLE void clearTiles();
    Q_PROPERTY(bool cloudVisible MEMBER cloudVisible_ NOTIFY viewChanged)
    Q_PROPERTY(bool cloudLoaded READ cloudLoaded NOTIFY cloudChanged)
    Q_PROPERTY(QVariantList beacons READ beacons NOTIFY beaconsChanged)
    bool cloudLoaded() const { return !cloudAtlas_.isNull(); }
    const QVariantList& beacons() const { return beacons_; }
    Q_INVOKABLE QString loadCloud(const QUrl& image, double west, double south, double east, double north);
    Q_INVOKABLE QString loadAptFile(const QUrl& file, const QString& tle, const QString& utc, int channel);
    Q_INVOKABLE QString loadAptScan(const QImage& scan, const QString& tle, const QString& utc, int channel);
    Q_INVOKABLE QString loadBeacons(const QUrl& geojson);
    Q_INVOKABLE void clearCloud();
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    bool loading() const { return bool(cancel_); }
    Q_INVOKABLE void cancelLoad();
    Q_INVOKABLE void requestCloud(const QUrl& image,double west,double south,double east,double north);
    Q_INVOKABLE void requestAptFile(const QUrl& file,const QString& tle,const QString& utc,int channel);
    Q_INVOKABLE void requestAptScan(const QImage& scan,const QString& tle,const QString& utc,int channel);
    Q_INVOKABLE void requestBeacons(const QUrl& file);
    Q_PROPERTY(bool placeLabels MEMBER placeLabels_ NOTIFY viewChanged)
    Q_PROPERTY(bool relief MEMBER relief_ NOTIFY viewChanged)
    Q_PROPERTY(bool regionalLines MEMBER regionalLines_ NOTIFY viewChanged)
    Q_PROPERTY(bool graticule MEMBER graticule_ NOTIFY viewChanged)
    Q_PROPERTY(bool daylight MEMBER daylight_ NOTIFY viewChanged)
    Q_PROPERTY(bool chineseNames MEMBER chineseNames_ NOTIFY viewChanged)
    Q_INVOKABLE QVector3D project(double lon, double lat) const;
    Q_INVOKABLE QVector3D projectAtAltitude(double lon, double lat, double altitudeKm) const;
    Q_INVOKABLE QVector3D coordinateAt(double x, double y) const;
    Q_INVOKABLE QPointF flatCenterFor(double lon, double lat, double x, double y, double scale) const;
    Q_INVOKABLE QVariantList findPlaces(const QString& query) const;
    Q_INVOKABLE void refreshSun(qint64 utcMs=0);
    void paint(QPainter* painter) override;
signals:
    void viewChanged();
    void cloudChanged();
    void loadingChanged();
    void layerReady(QString error);
    void tilePackChanged();
    void streetsChanged();
    void streetErrorChanged();
    void streetTilesChanged();
    void beaconsChanged();
private:
    struct Layer;
    void publish(Layer layer);
    void request(std::function<QString(Layer&)> read);
    std::shared_ptr<std::atomic_bool> cancel_;
    bool globe_ = false;
    double longitude_ = 0, latitude_ = 0, zoom_ = 1;
    RasterTiles tiles_;
    bool streets_=false;
    QString streetError_;
    std::unique_ptr<QNetworkAccessManager> streetNetwork_;
    QHash<quint64,QImage> streetTiles_;
    QList<quint64> streetOrder_;
    QHash<quint64,QNetworkReply*> streetRequests_;
    QHash<quint64,qint64> streetRetry_;
    void requestStreetTiles(const QSet<quint64>& visible,int level);
    QImage atlas_, cloudAtlas_;
    double cloudWest_=0, cloudSouth_=0, cloudNorth_=0, cloudSpan_=0;
    bool cloudVisible_ = true, placeLabels_ = true;
    bool relief_ = true, regionalLines_ = true, graticule_ = false, daylight_ = false, chineseNames_ = true;
    QPointF sun_;
    struct Place { double lon, lat; int rank; QString name, chinese; };
    void drawCartography(QPainter& painter, bool localTiles) const;
    void drawScale(QPainter& painter) const;
    QList<Place> places_;
    QVariantList beacons_;
    double radius() const;
};
}
