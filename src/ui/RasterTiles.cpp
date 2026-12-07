#include "app/UiText.h"
#include "ui/RasterTiles.h"
#include <QBuffer>
#include <QFileInfo>
#include <QImageReader>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QtConcurrentRun>
#include <QTextDocumentFragment>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace sdrx {
namespace {
constexpr quint64 mask=(quint64{1}<<24)-1;
class Connection {
public:
    explicit Connection(const QString& path) : id_(QUuid::createUuid().toString()), db(QSqlDatabase::addDatabase("QSQLITE",id_)) {
        db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=100"); db.setDatabaseName(path);
        if(db.open()) {QSqlQuery q(db);q.exec("PRAGMA trusted_schema=OFF");q.exec("PRAGMA query_only=ON");}
    }
    ~Connection() {db.close(); db={}; QSqlDatabase::removeDatabase(id_);}
private:
    QString id_;
public:
    QSqlDatabase db;
};
}
quint64 RasterTiles::key(int z,int x,int y) {return quint64(z)<<48 | quint64(x)<<24 | quint64(y);}
QPointF RasterTiles::mercator(double lon,double lat,int level) {
    constexpr double rad=std::numbers::pi/180.;
    int n=1<<level;
    double x=(lon+180.)/360.; x-=std::floor(x);
    double y=.5-std::asinh(std::tan(std::clamp(lat,-85.05112878,85.05112878)*rad))/(2*std::numbers::pi);
    return {n*x,std::clamp(y*n,0.,std::nextafter(double(n),0.))};
}
RasterTiles::RasterTiles(QObject* parent) : QObject(parent) {
    connect(&worker_,&QFutureWatcher<Batch>::finished,this,[this]{
        fetching_=false;
        inFlight_.clear();
        const auto batch=worker_.result();
        if (batch.generation==generation_) {
            for (auto it=batch.images.cbegin();it!=batch.images.cend();++it) {
                if (cache_.contains(it.key())) continue;
                cache_.insert(it.key(),it.value()); order_.append(it.key()); cacheBytes_+=it.value().sizeInBytes();
            }
            while (cacheBytes_>96*1024*1024 || order_.size()>1024) {
                cacheBytes_-=cache_.take(order_.takeFirst()).sizeInBytes();
            }
            emit changed();
        }
        fetch();
    });
}
QString RasterTiles::open(const QUrl& file) {
    if (!file.isLocalFile() || !QFileInfo(file.toLocalFile()).isFile()) return uiText("请选择本地栅格 MBTiles 文件");
    Connection c(file.toLocalFile());
    if (!c.db.isOpen()) return uiText("无法打开 SQLite 地图文件");
    QSqlQuery query(c.db);
    QHash<QString,QString> data;
    if (!query.exec("SELECT name,substr(value,1,1024) FROM metadata LIMIT 128")) return uiText("缺少 MBTiles 元数据");
    while (query.next()) data.insert(query.value(0).toString(),query.value(1).toString());
    const auto fmt=data.value("format").toLower();
    if (fmt!="png" && fmt!="jpg" && fmt!="jpeg" && fmt!="webp") return uiText("支持 PNG、JPEG 和 WebP 栅格瓦片");
    if (data.value("scheme").toLower()=="xyz") return uiText("此文件使用 XYZ 行号，请导入 TMS 行号的 MBTiles");
    if (!query.exec("SELECT zoom_level FROM tiles ORDER BY zoom_level LIMIT 1") || !query.next()) return uiText("文件中没有可读瓦片");
    const int low=query.value(0).toInt();
    if (!query.exec("SELECT zoom_level FROM tiles ORDER BY zoom_level DESC LIMIT 1") || !query.next()) return uiText("无法读取瓦片层级");
    const int high=query.value(0).toInt();
    if (low<0 || high<low || high>22) return uiText("支持 0 到 22 级地图瓦片");
    auto center=data.value("center").split(','); QVariantList focus;
    if (center.size()>=2) {
        bool a=false,b=false; const double lon=center[0].toDouble(&a),lat=center[1].toDouble(&b);
        if (a && b && std::abs(lat)<=85.05113 && std::abs(lon)<=180) focus={lon,lat,center.size()>2 ? std::clamp(center[2].toInt(),low,high) : low};
    }
    // A local pack without centre metadata should still open on a tile it actually contains.
    if (focus.isEmpty() && query.exec(QStringLiteral("SELECT tile_column,tile_row FROM tiles WHERE zoom_level=%1 LIMIT 1").arg(low)) && query.next()) {
        const double n=std::ldexp(1.,low),x=query.value(0).toDouble()+.5,y=n-query.value(1).toDouble()-.5;
        focus={360*x/n-180, std::atan(std::sinh(std::numbers::pi*(1-2*y/n)))*180/std::numbers::pi, low};
    }
    const auto attr=QTextDocumentFragment::fromHtml(data.value("attribution")).toPlainText().simplified().left(300);
    ++generation_; waiting_.clear();cache_.clear();order_.clear();cacheBytes_=0;path_=file.toLocalFile();low_=low;high_=high;center_=focus;
    credit_=data.value("name",QFileInfo(path_).baseName()).left(100)+(attr.isEmpty()?QString():QStringLiteral(" · ")+attr);
    emit changed();return {};
}
void RasterTiles::clear() {++generation_;path_.clear();credit_.clear();center_.clear();waiting_.clear();cache_.clear();order_.clear();cacheBytes_=0;emit changed();}
int RasterTiles::level(double worldPixels) const {int z=int(std::lround(std::log2(std::max(1.,worldPixels)/256.)));return z<low_-1 ? -1 : std::clamp(z,low_,high_);}
const QImage* RasterTiles::find(quint64 key) const {auto it=cache_.constFind(key);return it==cache_.cend()?nullptr:&it.value();}
void RasterTiles::request(QSet<quint64> keys,quint64 generation) {
    if (generation!=generation_ || !loaded()) return;
    for (auto k:keys) if (!cache_.contains(k) && !inFlight_.contains(k) && waiting_.size()<128) waiting_.insert(k);
    fetch();
}
void RasterTiles::fetch() {
    if (fetching_ || waiting_.isEmpty() || !loaded()) return;
    fetching_=true;
    auto keys=std::exchange(waiting_,{});inFlight_=keys;const auto path=path_;const auto generation=generation_;
    worker_.setFuture(QtConcurrent::run([path,generation,keys=std::move(keys)]{
        Batch result{generation,{}};Connection c(path); QSqlQuery q(c.db);
        q.prepare("SELECT tile_data FROM tiles WHERE zoom_level=? AND tile_column=? AND tile_row=? AND length(tile_data)<=4194304 LIMIT 1");
        for (auto k:keys) {
            int z=int(k>>48), x=int((k>>24)&mask), y=int(k&mask);
            q.bindValue(0,z);q.bindValue(1,x);q.bindValue(2,(1<<z)-1-y);
            QImage tile;
            if (q.exec() && q.next()) {
                auto bytes=q.value(0).toByteArray();QBuffer buffer(&bytes);buffer.open(QIODevice::ReadOnly);
                QImageReader decoder(&buffer);auto size=decoder.size();
                if (size.isValid() && size.width()<=1024 && size.height()<=1024) {
                    decoder.setScaledSize(QSize(256,256));tile=decoder.read().convertToFormat(QImage::Format_ARGB32);
                }
            }
            result.images.insert(k,tile);q.finish();
        }
        return result;
    }));
}
}
