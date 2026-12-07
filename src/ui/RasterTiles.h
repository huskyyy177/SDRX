#pragma once
#include <QFutureWatcher>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QUrl>
#include <QVariantList>
#include <QPointF>
#include <optional>

namespace sdrx {
// MBTiles uses Web Mercator with TMS rows. Tiles are fetched on a worker,
// decoded once, and sampled in geographic coordinates for either projection.
class RasterTiles final : public QObject {
    Q_OBJECT
public:
    explicit RasterTiles(QObject* parent=nullptr);
    QString open(const QUrl& file);
    void clear();
    void request(QSet<quint64> keys, quint64 generation);
    const QImage* find(quint64 key) const;
    bool loaded() const {return !path_.isEmpty();}
    int level(double worldPixels) const;
    quint64 generation() const {return generation_;}
    QString credit() const {return credit_;}
    QVariantList center() const {return center_;}
    static quint64 key(int z,int x,int y);
    static QPointF mercator(double lon,double lat,int level);
signals:
    void changed();
private:
    struct Batch { quint64 generation; QHash<quint64,QImage> images; };
    void fetch();
    QString path_,credit_;
    int low_=0,high_=0;
    bool fetching_=false;
    quint64 generation_=0;
    QVariantList center_;
    QSet<quint64> waiting_, inFlight_;
    QHash<quint64,QImage> cache_;
    QList<quint64> order_;
    qsizetype cacheBytes_=0;
    QFutureWatcher<Batch> worker_;
};
}
