#include "app/UiText.h"
#include "ui/EarthSurface.h"
#include "radio/Navigation.h"
#include <QFile>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QDataStream>
#include <QNetworkDiskCache>
#include <QStandardPaths>
#include <QTimer>
#include <QDateTime>
#include <QTimeZone>
#include <QPolygonF>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace sdrx {
namespace {
constexpr double rad = std::numbers::pi / 180.;
constexpr double earthKm = 6371.009;
constexpr double mercatorLimit = 85.0511287798066;
double mercatorY(double lat) {
    return .5 - std::asinh(std::tan(std::clamp(lat, -mercatorLimit, mercatorLimit)*rad))/(2*std::numbers::pi);
}
double mercatorLat(double y) { return std::atan(std::sinh(std::numbers::pi*(1-2*std::clamp(y,0.,1.))))/rad; }
struct ChartLine { quint8 kind; QPolygonF points; QRectF bounds; };
const QList<ChartLine>& chartLines() {
    static const auto lines = [] {
        QList<ChartLine> result;
        QFile file(":/qml/maps/chart-lines.bin");
        if (!file.open(QIODevice::ReadOnly) || file.read(5) != "SDRG1") return result;
        QDataStream in(&file);
        in.setByteOrder(QDataStream::LittleEndian);
        while (!in.atEnd()) {
            quint8 kind, count; in >> kind >> count;
            if (kind > 3 || count < 2) break;
            QPolygonF points; points.reserve(count);
            for (int i = 0; i < count; ++i) {
                qint32 x, y; in >> x >> y;
                points.append(QPointF(x / 10000., y / 10000.));
            }
            if (in.status() != QDataStream::Ok) break;
            const auto bounds = points.boundingRect();
            result.append({kind, std::move(points), bounds});
        }
        return result;
    }();
    return lines;
}
// Shared mip levels keep small globes smooth without repeatedly decoding the atlas.
const QImage& terrain(double worldPixels) {
    static const auto levels = [] {
        QList<QImage> images;
        images.append(QImage(":/qml/maps/relief.jpg").convertToFormat(QImage::Format_RGB32));
        while (images.last().width() > 768)
            images.append(images.last().scaledToWidth(images.last().width()/2, Qt::SmoothTransformation));
        return images;
    }();
    int level = 0;
    while (level+1 < levels.size() && levels[level+1].width() >= worldPixels) ++level;
    return levels[level];
}
double wrap(double deg) { return deg - 360 * std::floor((deg + 180) / 360); }
}
EarthSurface::EarthSurface(QQuickItem* parent) : QQuickPaintedItem(parent) {
    connect(this, &EarthSurface::viewChanged, this, [this] { update(); });
    connect(&tiles_, &RasterTiles::changed, this, [this]{update();});
    setOpaquePainting(true);
    // Keep the base texture indexed. A colour lookup on the globe saves a full
    // 128 MiB RGB texture for an unchanged offline chart.
    atlas_.load(":/qml/maps/earth.png");
    refreshSun();
    QFile file(":/qml/maps/places.json");
    if (file.open(QIODevice::ReadOnly)) {
        for (const auto& value : QJsonDocument::fromJson(file.readAll()).array()) {
            const auto row = value.toArray();
            if (row.size() >= 4) places_.append({row[0].toDouble(), row[1].toDouble(), row[2].toInt(), row[3].toString(), row.size() > 4 ? row[4].toString() : QString{}});
        }
    }
}
struct EarthSurface::Layer {
    QImage cloudAtlas_;
    double cloudWest_=0, cloudSouth_=0, cloudNorth_=0, cloudSpan_=0;
    QVariantList beacons_;
    std::shared_ptr<std::atomic_bool> cancel;
    QString error;
    QString loadCloud(const QUrl& url, double west, double south, double east, double north);
    QString loadAptFile(const QUrl& file, const QString& tle, const QString& utc, int channel);
    QString loadAptScan(const QImage& scan, const QString& tle, const QString& utc, int channel);
    QString loadBeacons(const QUrl& url);
};
void EarthSurface::publish(Layer layer) {
    if (!layer.cloudAtlas_.isNull()) {
        cloudAtlas_=std::move(layer.cloudAtlas_);
        cloudWest_=layer.cloudWest_;cloudNorth_=layer.cloudNorth_;
        cloudSouth_=layer.cloudSouth_;cloudSpan_=layer.cloudSpan_;
        emit cloudChanged();update();
    } else if (!layer.beacons_.empty()) {
        beacons_=std::move(layer.beacons_);emit beaconsChanged();
    }
}
void EarthSurface::cancelLoad() {
    if (!cancel_) return;
    *cancel_=true;cancel_.reset();emit loadingChanged();
}
void EarthSurface::request(std::function<QString(Layer&)> read) {
    if (cancel_) *cancel_=true;
    auto token=cancel_=std::make_shared<std::atomic_bool>(false);
    auto* watcher=new QFutureWatcher<Layer>(this);
    connect(watcher,&QFutureWatcher<Layer>::finished,this,[this,watcher,token]{
        watcher->deleteLater();
        if (token!=cancel_ || *token) return;
        cancel_.reset();
        auto layer=watcher->result();
        const auto error=layer.error;
        if (error.isEmpty()) publish(std::move(layer));
        emit loadingChanged();emit layerReady(error);
    });
    watcher->setFuture(QtConcurrent::run([read=std::move(read),token] {
        Layer layer;layer.cancel=token;
        if (!*token) {
            try {layer.error=read(layer);}
            catch (const std::exception& e) {layer.error=QString::fromUtf8(e.what());}
        }
        return layer;
    }));
    emit loadingChanged();
}
QString EarthSurface::loadCloud(const QUrl& url, double west, double south, double east, double north) {
    cancelLoad();
    Layer layer;
    if (auto error=layer.loadCloud(url,west,south,east,north);!error.isEmpty()) return error;
    publish(std::move(layer));return {};
}
void EarthSurface::requestCloud(const QUrl& url, double west, double south, double east, double north) {
    request([url,west,south,east,north](Layer& layer){return layer.loadCloud(url,west,south,east,north);});
}
QString EarthSurface::loadAptFile(const QUrl& file, const QString& tle, const QString& utc, int channel) {
    cancelLoad();
    Layer layer;
    if (auto error=layer.loadAptFile(file,tle,utc,channel);!error.isEmpty()) return error;
    publish(std::move(layer));return {};
}
void EarthSurface::requestAptFile(const QUrl& file, const QString& tle, const QString& utc, int channel) {
    request([file,tle,utc,channel](Layer& layer){return layer.loadAptFile(file,tle,utc,channel);});
}
QString EarthSurface::loadAptScan(const QImage& scan, const QString& tle, const QString& utc, int channel) {
    cancelLoad();
    Layer layer;
    if (auto error=layer.loadAptScan(scan,tle,utc,channel);!error.isEmpty()) return error;
    publish(std::move(layer));return {};
}
void EarthSurface::requestAptScan(const QImage& scan, const QString& tle, const QString& utc, int channel) {
    request([scan,tle,utc,channel](Layer& layer){return layer.loadAptScan(scan,tle,utc,channel);});
}
QString EarthSurface::loadBeacons(const QUrl& url) {
    cancelLoad();
    Layer layer;
    if (auto error=layer.loadBeacons(url);!error.isEmpty()) return error;
    publish(std::move(layer));return {};
}
void EarthSurface::requestBeacons(const QUrl& url) {
    request([url](Layer& layer){return layer.loadBeacons(url);});
}
QString EarthSurface::Layer::loadCloud(const QUrl& url, double west, double south, double east, double north) {
    if (!url.isLocalFile() || !(std::abs(west)<=180 && std::abs(east)<=180 && std::abs(north)<=90 && std::abs(south)<=90 && north>south))
        return uiText("需要本地等经纬度栅格和有效的西、南、东、北边界");
    double span = east-west;
    if (span < 0) span += 360;
    if (span <= 0) return uiText("请检查图像经度范围");
    QImageReader reader(url.toLocalFile());
    auto size = reader.size();
    if (!size.isValid() || qint64(size.width())*size.height()>64*1024*1024)
        return uiText("无法识别图像尺寸，最多支持 6400 万像素");
    if (size.width()>4096 || size.height()>4096) reader.setScaledSize(size.scaled(4096,4096,Qt::KeepAspectRatio));
    auto clouds=reader.read();
    if (clouds.isNull()) return reader.errorString();
    cloudAtlas_=clouds.convertToFormat(QImage::Format_ARGB32);
    cloudWest_=west;cloudNorth_=north;cloudSouth_=south;cloudSpan_=span;
    return {};
}
QString EarthSurface::Layer::loadAptFile(const QUrl& file, const QString& tle, const QString& utc, int channel) {
    if (!file.isLocalFile()) return uiText("请选择本地 APT 图像");
    QImageReader reader(file.toLocalFile());
    const QSize size = reader.size();
    if (size.width()!=2080 || size.height()<2 || size.height()>4096)
        return uiText("需要 2080 像素宽、2 至 4096 行的原始 APT 图像");
    return loadAptScan(reader.read(), tle, utc, channel);
}
QString EarthSurface::Layer::loadAptScan(const QImage& scan, const QString& tle, const QString& utc, int channel) {
    if (scan.width()!=2080 || scan.height()<2 || scan.height()>4096 || (channel!=0 && channel!=1))
        return uiText("需要完整的双通道 APT 扫描行");
    const auto start = QDateTime::fromString(utc.trimmed().isEmpty() ? scan.text("sdrx:first_line_utc") : utc.trimmed(), Qt::ISODateWithMs);
    if (!start.isValid() || start.timeSpec()==Qt::LocalTime)
        return uiText("首行时间需含日期、时刻和 UTC 时区，例如 2024-01-01T12:00:00Z");
    radio::AptSwath swath;
    try { swath = radio::aptSwath(tle, start, scan.height()); }
    catch (const std::exception& e) { return QString::fromUtf8(e.what()); }
    // Sync, space and telemetry are outside the 909 image samples of each channel.
    const QImage imagery = scan.copy(86 + 1040*channel, 0, 909, scan.height());
    // Warp once to a transparent geographic texture. EarthSurface already has a
    // single inverse projection for both the globe and the rectangular view.
    QImage raster(4096,2048,QImage::Format_ARGB32_Premultiplied);
    if (raster.isNull()) return uiText("无法分配云图纹理");
    raster.fill(Qt::transparent);
    QPainter pen(&raster);
    pen.setPen(Qt::NoPen);
    for (int y=0; y<swath.rows-1; ++y) {
        if (cancel && *cancel) return {};
        for (int x=0; x<swath.columns-1; ++x) {
            const QPoint corners[] = {{x,y},{x+1,y},{x+1,y+1},{x,y+1}};
            QPolygonF from, to;
            const double origin = swath.points[y*swath.columns+x].x();
            for (const auto& c : corners) {
                const auto geo = swath.points[c.y()*swath.columns+c.x()];
                const double longitude = origin + wrap(geo.x()-origin);
                from << QPointF(double(imagery.width())*c.x()/(swath.columns-1), double(imagery.height())*c.y()/(swath.rows-1));
                to << QPointF((180+longitude)*raster.width()/360, (90-geo.y())*raster.height()/180);
            }
            QTransform transform;
            if (!QTransform::quadToQuad(from,to,transform)) continue;
            QBrush texture(imagery);
            texture.setTransform(transform);
            pen.setBrush(texture);
            pen.drawPolygon(to);
            // The same cell may straddle the antimeridian in either direction.
            const auto bounds = to.boundingRect();
            if (bounds.left()<0 || bounds.right()>raster.width()) {
                pen.save(); pen.translate(bounds.left()<0 ? raster.width() : -raster.width(),0);
                pen.drawPolygon(to); pen.restore();
            }
        }
    }
    pen.end();
    cloudAtlas_ = std::move(raster);
    cloudWest_=-180; cloudSpan_=360; cloudSouth_=-90; cloudNorth_=90;
    return {};
}
QString EarthSurface::Layer::loadBeacons(const QUrl& url) {
    QFile file(url.toLocalFile());
    if (!url.isLocalFile() || !file.open(QIODevice::ReadOnly) || file.size()>4*1024*1024)
        return uiText("请选择 4 MiB 以内的本地 GeoJSON 文件");
    const auto doc = QJsonDocument::fromJson(file.readAll()).object();
    if (doc.value("type")!="FeatureCollection" || !doc.value("features").isArray())
        return uiText("需要含 Point 信标的 GeoJSON FeatureCollection");
    QVariantList result;
    QSet<QString> ids;
    const auto features=doc.value("features").toArray();
    for (const auto& v : features) {
        const auto item=v.toObject(), geom=item.value("geometry").toObject(), props=item.value("properties").toObject();
        if (geom.value("type")!="Point") continue;
        const auto pair=geom.value("coordinates").toArray();
        if (pair.size()<2 || !pair[0].isDouble() || !pair[1].isDouble()) return uiText("信标坐标格式错误");
        const double lon=pair[0].toDouble(), lat=pair[1].toDouble();
        const auto name=props.value("name").toString().trimmed().left(80);
        if (name.isEmpty() || std::abs(lon)>180 || std::abs(lat)>90 || result.size()>=2048) return uiText("请检查台名与经纬度，最多支持 2048 个信标");
        const auto uid="beacon/"+name+"/"+QString::number(lon,'f',6)+"/"+QString::number(lat,'f',6);
        if (ids.contains(uid)) continue;
        ids.insert(uid);
        result.append(QVariantMap{{"uid",uid},{"kind","beacon"},{"id",name},{"source","信标"},{"lon",lon},{"lat",lat},
                                  {"detail",props.value("description").toString().left(256)}});
    }
    if (result.isEmpty()) return uiText("文件中没有带名称的点信标");
    beacons_=std::move(result); return {};
}
QString EarthSurface::openTiles(const QUrl& file) {
    auto result=tiles_.open(file);
    if (result.isEmpty()) { setStreets(false); emit tilePackChanged(); }
    return result;
}
void EarthSurface::setStreets(bool enabled) {
    if (streets_==enabled) return;
    streets_=enabled;
    if (enabled && !streetNetwork_) {
        streetNetwork_=std::make_unique<QNetworkAccessManager>();
        auto* disk=new QNetworkDiskCache(streetNetwork_.get());
        disk->setCacheDirectory(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+"/map/osm");
        disk->setMaximumCacheSize(160LL*1024*1024);
        streetNetwork_->setCache(disk);
    }
    if (!enabled) {
        const auto active=streetRequests_.values();
        for (auto* reply : active) reply->abort();
        streetRetry_.clear();
    }
    if (!streetError_.isEmpty()) { streetError_.clear(); emit streetErrorChanged(); }
    emit streetsChanged(); update();
}
void EarthSurface::requestStreetTiles(const QSet<quint64>& visible,int level) {
    if (!streets_ || !streetNetwork_) return;
    const auto now=QDateTime::currentMSecsSinceEpoch();
    // Only issue requests for tiles intersecting the current viewport at this zoom.
    for (auto key : visible) {
        if (streetRequests_.size()>=3) break;
        if (streetRequests_.contains(key) || streetTiles_.contains(key) || streetRetry_.value(key)>now) continue;
        const auto z=int(key>>48),x=int((key>>24)&0xffffff),y=int(key&0xffffff);
        if (z!=level) continue;
        QNetworkRequest request(QUrl(QStringLiteral("https://tile.openstreetmap.org/%1/%2/%3.png").arg(z).arg(x).arg(y)));
        request.setRawHeader("User-Agent",("SDRX/"+QCoreApplication::applicationVersion()+" (desktop radio map)").toUtf8());
        request.setTransferTimeout(12000);
        auto* reply=streetNetwork_->get(request);
        streetRequests_.insert(key,reply);
        connect(reply,&QNetworkReply::finished,this,[this,reply,key]{
            streetRequests_.remove(key);
            const auto bytes=reply->error()==QNetworkReply::NoError ? reply->readAll() : QByteArray{};
            QImage tile;
            if (reply->error()==QNetworkReply::NoError && bytes.size()<1024*1024 && tile.loadFromData(bytes,"PNG") && tile.size()==QSize(256,256)) {
                streetTiles_.insert(key,tile.convertToFormat(QImage::Format_RGB32));
                streetOrder_.append(key);
                if (streetOrder_.size()>192) streetTiles_.remove(streetOrder_.takeFirst());
                streetRetry_.remove(key);
                emit streetTilesChanged();
                if (!streetError_.isEmpty()) { streetError_.clear(); emit streetErrorChanged(); }
            } else if (streets_ && reply->error()!=QNetworkReply::OperationCanceledError) {
                const auto retry=reply->rawHeader("Retry-After");
                bool numeric=false;
                auto seconds=retry.toLongLong(&numeric);
                if (!retry.isEmpty() && !numeric)
                    seconds=QDateTime::currentDateTimeUtc().secsTo(QDateTime::fromString(QString::fromLatin1(retry),Qt::RFC2822Date));
                const qint64 delay=std::clamp(seconds,30LL,7LL*86400)*1000;
                streetRetry_.insert(key,QDateTime::currentMSecsSinceEpoch()+delay);
                if (streetRetry_.size()>256) streetRetry_.erase(streetRetry_.begin());
                const QString message=uiText("街道瓦片暂不可用，显示离线底图");
                if (streetError_!=message) { streetError_=message; emit streetErrorChanged(); }
                QTimer::singleShot(int(delay)+50,this,[this]{ if (streets_) update(); });
            }
            reply->deleteLater(); update();
        });
    }
}
void EarthSurface::clearTiles() { tiles_.clear(); emit tilePackChanged(); }
void EarthSurface::clearCloud() { cancelLoad();cloudAtlas_={}; emit cloudChanged(); update(); }
double EarthSurface::radius() const { return .42 * std::min(width(), height()) * zoom_; }
QVector3D EarthSurface::project(double lon, double lat) const { return projectAtAltitude(lon, lat, 0); }
QVector3D EarthSurface::projectAtAltitude(double lon, double lat, double altitudeKm) const {
    const double delta = wrap(lon - longitude_);
    if (!globe_) {
        const double world = width() * zoom_;
        return {float(width()/2 + world*delta/360), float(height()/2 + world*(mercatorY(lat)-mercatorY(latitude_))),
                std::abs(lat) <= mercatorLimit ? 1.f : -1.f};
    }
    const double a=delta*rad, b=lat*rad, c=latitude_*rad, t=std::cos(b)*std::cos(a);
    const double east=std::cos(b)*std::sin(a), north=std::cos(c)*std::sin(b)-std::sin(c)*t;
    const double up=std::sin(c)*std::sin(b)+std::cos(c)*t;
    const double shell=1+std::max(0.,altitudeKm)/earthKm;
    // Far-side objects can still be seen above the apparent limb. Ground points use the exact horizon sign.
    const bool aboveLimb=altitudeKm>0 && shell*shell*(east*east+north*north)>=1;
    return {float(width()/2+radius()*shell*east), float(height()/2-radius()*shell*north),
            float(up<0 && aboveLimb ? 0. : up)};
}
QVector3D EarthSurface::coordinateAt(double x, double y) const {
    if (width()<=0 || height()<=0 || zoom_<=0) return {0,0,-1};
    if (!globe_) {
        const double world=width()*zoom_, my=mercatorY(latitude_)+(y-height()/2)/world;
        return {float(wrap(longitude_+(x-width()/2)*360/world)),float(mercatorLat(my)),my>=0 && my<=1 ? 1.f : -1.f};
    }
    const double east=(x-width()/2)/radius(), north=(height()/2-y)/radius();
    const double square=1-east*east-north*north;
    if (square<0) return {0,0,-1};
    const double up=std::sqrt(square), c=latitude_*rad;
    const double lat=std::asin(std::clamp(north*std::cos(c)+up*std::sin(c),-1.,1.));
    return {float(wrap(longitude_+std::atan2(east,up*std::cos(c)-north*std::sin(c))/rad)),float(lat/rad),1};
}
QPointF EarthSurface::flatCenterFor(double lon,double lat,double x,double y,double scale) const {
    const double world=std::max(1.,width()*scale);
    const double margin=std::min(.5,height()/(2*world));
    const double cy=std::clamp(mercatorY(lat)+(height()/2-y)/world, margin, 1-margin);
    return {wrap(lon+(width()/2-x)*360/world),mercatorLat(cy)};
}
void EarthSurface::refreshSun(qint64 utcMs) {
    const auto utc=utcMs ? QDateTime::fromMSecsSinceEpoch(utcMs,QTimeZone::UTC) : QDateTime::currentDateTimeUtc();
    sun_=radio::subsolarPoint(utc); update();
}
QVariantList EarthSurface::findPlaces(const QString& query) const {
    const auto needle=query.trimmed();
    QVariantList exact,starts,contains;
    if (needle.size()<2) return exact;
    for (const auto& place : places_) {
        const bool equal=place.name.compare(needle,Qt::CaseInsensitive)==0 || place.chinese==needle;
        const bool prefix=place.name.startsWith(needle,Qt::CaseInsensitive) || place.chinese.startsWith(needle);
        if (!prefix && !place.name.contains(needle,Qt::CaseInsensitive) && !place.chinese.contains(needle)) continue;
        auto& bucket=equal ? exact : prefix ? starts : contains;
        if (bucket.size()<8) bucket.append(QVariantMap{{"name",chineseNames_ && !place.chinese.isEmpty()?place.chinese:place.name},
                                                        {"lon",place.lon},{"lat",place.lat}});
    }
    exact.append(starts); exact.append(contains);
    return exact.mid(0,8);
}
void EarthSurface::paint(QPainter* p) {
    const int w = qRound(width()), h = qRound(height());
    if (!w || !h) return;
    const QColor background(globe_ ? "#0a1624" : "#213442");
    p->fillRect(boundingRect(), background);
    const double r=radius(), sinLat=std::sin(latitude_*rad), cosLat=std::cos(latitude_*rad);
    const double world=width()*zoom_, centerY=mercatorY(latitude_);
    const QImage& map=relief_ ? terrain(globe_ ? 2*std::numbers::pi*r : world) : atlas_;
    if (map.isNull() || r<=0) return;
    p->setRenderHint(QPainter::SmoothPixmapTransform);
    const bool cloud=cloudVisible_ && cloudLoaded();
    const double worldPixels=globe_ ? 2*std::numbers::pi*r*std::max(.02,cosLat) : world;
    const int z=streets_ ? std::clamp(int(std::lround(std::log2(std::max(1.,worldPixels)/256.))),0,19)
                         : tiles_.loaded() ? tiles_.level(worldPixels) : -1;
    if (!globe_ && z<0 && !cloud && zoom_<8) {
        // Source images are equirectangular. Small horizontal strips follow Mercator's non-linear latitude.
        const double left=width()/2-world*(.5+longitude_/360);
        const double top=std::max(0.,height()/2-world*centerY), bottom=std::min(height(),height()/2+world*(1-centerY));
        for (double y=top; y<bottom; y+=4) {
            const double end=std::min(bottom,y+4);
            const double a=(90-mercatorLat(centerY+(y-height()/2)/world))*map.height()/180;
            const double b=(90-mercatorLat(centerY+(end-height()/2)/world))*map.height()/180;
            for (int copy=-1;copy<=1;++copy) {
                const double x=left+copy*world;
                if (x<width() && x+world>0) p->drawImage(QRectF(x,y,world,end-y),map,QRectF(0,a,map.width(),b-a));
            }
        }
    } else {
        QImage surface(w,h,QImage::Format_RGB32); surface.fill(background);
        const double hour=wrap(sun_.x()-longitude_)*rad, decl=sun_.y()*rad;
        const double sunEast=std::cos(decl)*std::sin(hour);
        const double sunNorth=cosLat*std::sin(decl)-sinLat*std::cos(decl)*std::cos(hour);
        const double sunUp=sinLat*std::sin(decl)+cosLat*std::cos(decl)*std::cos(hour);
        QSet<quint64> missing;
        quint64 lastKey=~quint64{};
        const QImage* tile=nullptr;
        const auto blend=[](QRgb bg,QRgb fg,double opacity) {
            double a=opacity*qAlpha(fg)/255.;
            return qRgb(int(qRed(bg)*(1-a)+qRed(fg)*a),int(qGreen(bg)*(1-a)+qGreen(fg)*a),int(qBlue(bg)*(1-a)+qBlue(fg)*a));
        };
        for (int y=0;y<h;++y) {
            const double north=(height()/2-y-.5)/r,limit=1-north*north;
            if (globe_ && limit<=0) continue;
            const double half=globe_ ? r*std::sqrt(limit) : width();
            const int begin=globe_ ? int(std::max(0.,std::ceil(width()/2-half-.5))) : 0;
            const int end=globe_ ? int(std::min(double(w),std::ceil(width()/2+half-.5))) : w;
            auto* pixels=reinterpret_cast<QRgb*>(surface.scanLine(y));
            const double my=centerY+(y+.5-height()/2)/world;
            if (!globe_ && (my<0 || my>1)) continue;
            const double flatLat=mercatorLat(my);
            const auto flatY=z>=0 && !globe_ ? RasterTiles::mercator(0,flatLat,z).y() : 0.;
            const double flatSourceY=(90-flatLat)*map.height()/180-.5;
            const int flatRow=std::clamp(int(std::floor(flatSourceY)),0,map.height()-2);
            for (int x=begin;x<end;++x) {
                double lon,lat,light=1,limb=0;
                if (globe_) {
                    const double east=(x+.5-width()/2)/r, up=std::sqrt(std::max(0.,limit-east*east));
                    lat=std::asin(std::clamp(north*cosLat+up*sinLat,-1.,1.))/rad;
                    lon=wrap(longitude_+std::atan2(east,up*cosLat-north*sinLat)/rad);
                    light=.72+.28*up;
                    if (daylight_) {
                        const double solar=east*sunEast+north*sunNorth+up*sunUp;
                        light*=.30+.70*std::clamp((solar+.12)/.34,0.,1.);
                    }
                    limb=std::max(0.,1-up*3)*.33;
                } else {lat=flatLat;lon=wrap(longitude_+((x+.5)/width()-.5)*360/zoom_);}
                const int row=std::clamp(int((90-lat)*map.height()/180),0,map.height()-1);
                const int col=std::clamp(int((lon+180)*map.width()/360),0,map.width()-1);
                QRgb pixel=map.pixel(col,row);
                if (relief_ && !globe_ && zoom_>=8) {
                    const double sx=(lon+180)*map.width()/360-.5;
                    const int ix=int(std::floor(sx)),iy=flatRow;
                    const double fx=sx-ix,fy=std::clamp(flatSourceY-iy,0.,1.);
                    const int x0=(ix+map.width())%map.width(),x1=(x0+1)%map.width();
                    const auto* top=reinterpret_cast<const QRgb*>(map.constScanLine(iy));
                    const auto* bottom=reinterpret_cast<const QRgb*>(map.constScanLine(iy+1));
                    pixel=blend(blend(top[x0],top[x1],fx),blend(bottom[x0],bottom[x1],fx),fy);
                }
                if (globe_) {
                    pixel=qRgb(int(qRed(pixel)*light),int(qGreen(pixel)*light),int(qBlue(pixel)*light));
                    if (limb>0) pixel=blend(pixel,qRgb(133,193,222),limb);
                }
                if (z>=0 && std::abs(lat)<=85.05112878) {
                    const auto uv=globe_ ? RasterTiles::mercator(lon,lat,z) : QPointF((lon+180)/360*(1<<z),flatY);
                    const int tx=int(uv.x()),ty=int(uv.y()); const auto key=RasterTiles::key(z,tx,ty);
                    if (key!=lastKey) {
                        lastKey=key;
                        if (streets_) {
                            const auto it=streetTiles_.constFind(key);
                            tile=it==streetTiles_.cend() ? nullptr : &it.value();
                        } else tile=tiles_.find(key);
                        if (!tile && missing.size()<128) missing.insert(key);
                    }
                    if (tile && !tile->isNull()) {
                        const auto fg=tile->pixel(std::min(tile->width()-1,int((uv.x()-tx)*tile->width())),
                                                  std::min(tile->height()-1,int((uv.y()-ty)*tile->height())));
                        pixel=qAlpha(fg)==255 ? fg : blend(pixel,fg,1.);
                        if (globe_ && daylight_) pixel=qRgb(int(qRed(pixel)*light),int(qGreen(pixel)*light),int(qBlue(pixel)*light));
                    }
                }
                if (cloud && lat<=cloudNorth_ && lat>=cloudSouth_) {
                    double delta=lon-cloudWest_;if (delta<0) delta+=360;
                    if (delta>=0 && delta<cloudSpan_) {
                        const int cx=int(delta/cloudSpan_*cloudAtlas_.width());
                        const int cy=std::min(cloudAtlas_.height()-1,int((cloudNorth_-lat)/(cloudNorth_-cloudSouth_)*cloudAtlas_.height()));
                        pixel=blend(pixel,cloudAtlas_.pixel(cx,cy),.76);
                    }
                }
                pixels[x]=pixel;
            }
        }
        p->drawImage(QPointF(),surface);
        if (globe_ && r < 1.5*std::max(w,h)) {
            p->setRenderHint(QPainter::Antialiasing);
            const auto center=boundingRect().center();
            for (int i=6;i>=1;--i) {
                p->setPen(QPen(QColor(108,186,227,8+(6-i)*(6-i)*3),1.2));
                p->setBrush(Qt::NoBrush); p->drawEllipse(center,r+i-.6,r+i-.6);
            }
        }
        if (!missing.isEmpty()) QMetaObject::invokeMethod(this,[this,keys=std::move(missing),version=tiles_.generation(),online=streets_,z]() mutable {
            if (online) requestStreetTiles(keys,z);
            else if (!streets_) tiles_.request(std::move(keys),version);
        },Qt::QueuedConnection);
    }
    drawCartography(*p,z>=0);
    drawScale(*p);
}
void EarthSurface::drawCartography(QPainter& painter,bool localTiles) const {
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    const double world=width()*zoom_;
    auto appendGeo=[&](QPainterPath& path,const QPolygonF& geo) {
        QVector3D last; bool connected=false;
        for (const auto& ll : geo) {
            const auto point=project(ll.x(),ll.y());
            if (point.z()<0) { connected=false; continue; }
            if (!connected) path.moveTo(point.toPointF());
            else if (!globe_ && std::abs(point.x()-last.x())>world/2) {
                const double shift=point.x()>last.x() ? world : -world;
                path.lineTo(point.x()-shift,point.y()); path.moveTo(last.x()+shift,last.y()); path.lineTo(point.toPointF());
            } else path.lineTo(point.toPointF());
            connected=true; last=point;
        }
    };
    double westSpan=180/zoom_,south=coordinateAt(width()/2,height()).y(),north=coordinateAt(width()/2,0).y();
    if (globe_) {
        const double cap=std::asin(std::min(1.,std::hypot(width()/2,height()/2)/radius()));
        north=std::min(90.,latitude_+cap/rad); south=std::max(-90.,latitude_-cap/rad);
        westSpan=(north>=90 || south<=-90) ? 180. : std::asin(std::clamp(std::sin(cap)/std::cos(latitude_*rad),0.,1.))/rad;
    }
    const auto inView=[&](const QRectF& b) {
        return b.top()<=north && b.bottom()>=south && std::abs(wrap(b.center().x()-longitude_))<=westSpan+b.width()/2;
    };
    if (regionalLines_ && !localTiles) {
        QPainterPath paths[4];
        for (const auto& line : chartLines()) {
            constexpr double minimumZoom[4]={5,1,5,15};
            if (zoom_>=minimumZoom[line.kind] && inView(line.bounds)) appendGeo(paths[line.kind],line.points);
        }
        const QColor light[]={QColor(65,141,178,172),QColor(106,91,81,160),QColor(136,109,111,150),QColor(181,107,71,198)};
        const QColor dark[]={QColor("#528ba6"),QColor("#91a49a"),QColor("#798782"),QColor("#d2a67c")};
        for (int kind=0;kind<4;++kind) {
            if (paths[kind].isEmpty()) continue;
            QPen pen(relief_ ? light[kind] : dark[kind], kind==1 ? 1.1 : .85);
            if (kind==2) pen.setStyle(Qt::DashLine);
            if (kind==3 && relief_) { painter.setPen(QPen(QColor(249,230,188,212),2.2)); painter.drawPath(paths[kind]); }
            painter.setPen(pen); painter.drawPath(paths[kind]);
        }
    }
    if (graticule_ && zoom_<=32) {
        const int spacing=zoom_>=8 ? 5 : zoom_>=3 ? 15 : 30;
        QPainterPath grid;
        for (int lon=-180;lon<180;lon+=spacing) {
            QPolygonF points; for (int lat=-90;lat<=90;lat+=2) points<<QPointF(lon,lat);
            appendGeo(grid,points);
        }
        for (int lat=-90+spacing;lat<90;lat+=spacing) {
            QPolygonF points; for (int lon=-180;lon<=180;lon+=2) points<<QPointF(lon,lat);
            appendGeo(grid,points);
        }
        painter.setPen(QPen(relief_ ? QColor(65,81,84,125) : QColor(165,194,203,125),.8,Qt::DotLine));
        painter.drawPath(grid);
    }
    if (!placeLabels_ || (streets_ && !streetTiles_.isEmpty())) return;
    const int maxRank=std::clamp(int(1+std::log2(std::max(1.,zoom_))*1.65),0,10);
    auto font=painter.font(); font.setPixelSize(12); painter.setFont(font);
    const QFontMetricsF metrics(font); QList<QRectF> labels;
    for (const auto& place : places_) {
        if (place.rank>maxRank) break;
        if (!inView(QRectF(place.lon,place.lat,0,0))) continue;
        const auto point=project(place.lon,place.lat); const QPointF dot=point.toPointF();
        if (point.z()<(globe_ ? .08 : 0.) || !boundingRect().contains(dot)) continue;
        const auto& name=chineseNames_ && !place.chinese.isEmpty() ? place.chinese : place.name;
        const QRectF box(dot+QPointF(4,-metrics.height()/2),QSizeF(metrics.horizontalAdvance(name)+2,metrics.height()));
        if (!boundingRect().contains(box) || std::any_of(labels.cbegin(),labels.cend(),[&](const QRectF& b){return b.intersects(box);})) continue;
        labels.append(box.adjusted(-8,-4,8,4));
        const bool paper=relief_ && !localTiles && !(globe_ && daylight_);
        painter.setPen(QPen(paper ? QColor("#faf3db") : QColor("#243540"),1));
        painter.setBrush(paper ? QColor("#535e55") : QColor("#e7e6d6")); painter.drawEllipse(dot,2,2);
        painter.setPen(paper ? QColor(255,251,230,228) : QColor(20,32,43,232));
        for (const auto& offset : {QPointF(-1,0),QPointF(1,0),QPointF(0,-1),QPointF(0,1)})
            painter.drawText(box.translated(offset),Qt::AlignVCenter,name);
        painter.setPen(paper ? QColor("#253c3c") : QColor("#f4f5e7")); painter.drawText(box,Qt::AlignVCenter,name);
    }
}
void EarthSurface::drawScale(QPainter& p) const {
    if (width()<120 || height()<70) return;
    const double kmPerPixel=globe_ ? earthKm/radius() : 2*std::numbers::pi*earthKm*std::cos(latitude_*rad)/(width()*zoom_);
    const double target=std::min(100.,width()/4)*kmPerPixel;
    if (!(target>0)) return;
    const double magnitude=std::pow(10.,std::floor(std::log10(target))), n=target/magnitude;
    const double km=magnitude*(n>=5 ? 5 : n>=2 ? 2 : 1), length=km/kmPerPixel;
    const auto text=km>=1 ? QString::number(km,'g',4)+" km" : QString::number(km*1000,'g',3)+" m";
    auto font=p.font(); font.setPixelSize(11); p.setFont(font);
    const double padding=6, w=std::max(length,QFontMetricsF(font).horizontalAdvance(text))+2*padding;
    const QRectF box(8,height()-33,w,25);
    p.setPen(Qt::NoPen); p.setBrush(QColor(15,30,42,200)); p.drawRoundedRect(box,3,3);
    p.setPen(QPen(QColor("#fff8e4"),1.4));
    p.drawText(box.adjusted(padding,1,-1,-6),Qt::AlignLeft|Qt::AlignVCenter,text);
    const QPointF a(box.left()+padding,box.bottom()-4), b=a+QPointF(length,0);
    p.drawLine(a,b); p.drawLine(a,a-QPointF(0,4)); p.drawLine(b,b-QPointF(0,4));
}
}
