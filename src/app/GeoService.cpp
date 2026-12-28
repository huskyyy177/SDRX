#include "app/UiText.h"
#include "app/GeoService.h"
#include "app/AppController.h"
#include "geo/OrbitCatalog.h"
#include "radio/NativeChannel.h"
#include "radio/SignalAnalysis.h"
#include "radio/Rotator.h"
#include <QtConcurrent>
#include <QNetworkReply>
#include <QSaveFile>
#include <QTimeZone>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <cmath>
#include <numbers>

namespace sdrx {
namespace {
qint64 now() {return QDateTime::currentMSecsSinceEpoch();}
QString iso(qint64 t) {return QDateTime::fromMSecsSinceEpoch(t,QTimeZone::UTC).toString(Qt::ISODateWithMs);}
QString text(const std::string& s) {return QString::fromStdString(s);}
QByteArray local(const QUrl& url) {
    QFile f(url.toLocalFile());
    if(!url.isLocalFile() || !f.open(QIODevice::ReadOnly) || f.size()>16*1024*1024) return {};
    return f.readAll();
}
}
GeoService::GeoService(AppController& app,const QString& dir):
    QObject(&app),app_(app),settings_(QDir(dir).filePath("geo.ini"),QSettings::IniFormat),
    archive_(QDir(dir).filePath("geo.sqlite")) {
    writer_.setMaxThreadCount(1);
    catalog_=settings_.value("catalog").toList();
    if (app_.inspectOnly_) {
        // A standalone read-only client may inspect a saved queue without
        // resuming captures, pointing an antenna or refreshing online data.
        jobs_=settings_.value("jobs").toList();
        reports_=archive_.recentMissions();
        return;
    }
    window_.setSingleShot(true);
    window_.setTimerType(Qt::PreciseTimer);
    connect(&window_,&QTimer::timeout,this,[this]{tick();armWindow();});
    restoreJobs();
    connect(&timer_,&QTimer::timeout,this,[this]{collect();tick();surveyTick();});
    connect(&surveyWorker_,&QFutureWatcher<QVariantMap>::finished,this,&GeoService::surveyFinished);
    timer_.start(300);
    connect(&forecast_,&QFutureWatcher<QVariantMap>::finished,this,[this]{
        prediction_=forecast_.result();
        prediction_["forecastId"]=params_.value("forecastId");
        message(prediction_.value("error",uiText("预报完成 · %1 次过境").arg(prediction_["passes"].toList().size())).toString());
        emit predictionChanged();
    });
    connect(&refresh_,&QTimer::timeout,this,[this]{
        if(!feed().isEmpty() && now()-settings_.value("updated",0).toLongLong()>=6*3600000)
            updateCatalog(feed(),true);
    });
    refresh_.start(3600000);
    if(!feed().isEmpty()) QTimer::singleShot(1000,this,[this]{
        if(!feed().isEmpty() && now()-settings_.value("updated",0).toLongLong()>=6*3600000) updateCatalog(feed(),true);
    });
}
GeoService::~GeoService() {
    closing_=true;
    window_.stop();
    timer_.stop();
    stopSurvey();
    surveyWorker_.waitForFinished();
    collect();
    if(automated()) finish(uiText("退出程序"));
    if(app_.engine_ && app_.recordingIq()) app_.engine_->stopIqRecording();
    collect();
    writer_.waitForDone();
}
void GeoService::message(const QString& msg) {status_=msg;emit statusChanged();}
QString GeoService::archiveError() const {
    return archive_.error+(missed_?uiText(" · 缓冲丢失 %1 条").arg(missed_):QString());
}
void GeoService::ingest(const QByteArray& bytes) {
    auto rows=geo::elements(bytes);
    if(rows.isEmpty()) {message(uiText("没有可用的 TLE / OMM 记录，保留原目录"));return;}
    catalog_=rows;
    settings_.setValue("catalog",catalog_);
    settings_.setValue("updated",now());
    message(uiText("已载入 %1 颗卫星").arg(rows.size()));
    emit catalogChanged();
}
void GeoService::importCatalog(const QUrl& url) {ingest(local(url));}
void GeoService::updateCatalog(const QString& group,bool automatic) {
    if(group.isEmpty()) {settings_.remove("feed");emit catalogChanged();message(uiText("已关闭自动更新"));return;}
    if(updating_ || !QRegularExpression("^[a-z0-9-]{1,40}(/TLE)?$").match(group).hasMatch()) return;
    const auto format=group.endsWith("/TLE")?"TLE":"JSON";
    settings_.setValue("feed",automatic?group:QString{});
    updating_=true;emit catalogChanged();
    QNetworkRequest request(QUrl("https://celestrak.org/NORAD/elements/gp.php?GROUP="+group.section('/',0,0)+"&FORMAT="+format));
    request.setTransferTimeout(20000);
    auto reply=net_.get(request);
    connect(reply,&QNetworkReply::readyRead,reply,[reply]{if(reply->bytesAvailable()>16*1024*1024) reply->abort();});
    connect(reply,&QNetworkReply::finished,this,[this,reply]{
        updating_=false;emit catalogChanged();
        if(reply->error()!=QNetworkReply::NoError) message("CelesTrak · "+reply->errorString());
        else ingest(reply->readAll());
        reply->deleteLater();
    });
}
void GeoService::remember(double lat,double lon,QString elements,double hz,QString mode) {
    if(!(std::abs(lat)<=90 && std::abs(lon)<=180 && validReceiveFrequency(hz))) {message(uiText("请检查观测站坐标和下行频率"));return;}
    if(!elements.isEmpty() && geo::elements(elements.toUtf8()).size()!=1) {message(uiText("请提供单颗卫星的有效星历"));return;}
    settings_.setValue("station",QVariantMap{{"lat",lat},{"lon",lon},{"tle",elements},{"hz",hz},{"mode",mode}});
    settings_.sync();
    emit stationChanged();
    message(uiText("已保存站址和下行参数"));
}
void GeoService::stopRotor() {
    if(automated()) {active_["rotor"]=false;active_.remove("pointed");emit jobsChanged();}
    app_.rotator_->stopMotion();
}
QString GeoService::predict(QString tle,double lat,double lon,double hz,int days) {
    if(computing()) return {};
    const auto id=QUuid::createUuid().toString(QUuid::Id128);
    params_={{"tle",tle},{"lat",lat},{"lon",lon},{"hz",hz},{"forecastId",id}};
    prediction_={{"forecastId",id}};
    forecast_.setFuture(QtConcurrent::run([=]{return geo::forecast(tle,lat,lon,hz,QDateTime::currentDateTimeUtc(),days);}));
    emit predictionChanged();
    return id;
}
QVariantList GeoService::coverage(double lat,double lon,double km) {return geo::footprint(lat,lon,km);}
QVariantList GeoService::query(QString term,qint64 from,qint64 to) {
    return archive_.search(term.trimmed(),from,to>0?to:std::numeric_limits<qint64>::max());
}
void GeoService::exportRows(QUrl url,QString format,QVariantList rows) {
    if(!url.isLocalFile()) return;
    auto err=geo::Archive::write(url.toLocalFile(),format,rows);
    message(err.isEmpty()?uiText("已导出 %1 条 · %2").arg(rows.size()).arg(url.toLocalFile()):err);
}
QVariantList GeoService::snapshot(qint64 utc) {return archive_.targets(utc);}
QVariantList GeoService::missionSnapshot(const QString& id,qint64 utc) {return archive_.missionTargets(id,utc);}
void GeoService::saveTrack(const TrackSegment& part,const QString& mission) {
    const auto db=QDir(app_.configDirectory_).filePath("geo.sqlite");
    writer_.start([this,db,part,mission] {
        geo::Archive output(db);
        const auto error=output.saveTrack(part.path,part.start,part.end,mission);
        if (!mission.isEmpty() && !error.isEmpty()) trackErrors_[mission]=error;
        if (!error.isEmpty()) QMetaObject::invokeMethod(this,[this,error]{message(uiText("轨迹保存失败 · ")+error);},Qt::QueuedConnection);
    });
}

void GeoService::markMissionEvent(QVariantMap& row,bool snapshot) {
    row["recording"]=active_["iq"];
    row["mission"]=active_["id"];
    row["phase"]=snapshot ? "snapshot" : "stream";
    const auto count=snapshot ? "snapshotPackets" : "packets";
    active_[count]=active_.value(count).toLongLong()+1;
    auto ids=active_.value("identities").toStringList();
    const auto key=row["id"].toString();
    if (!key.isEmpty() && ids.size()<64 && !ids.contains(key)) {ids<<key;active_["identities"]=ids;}
}

void GeoService::archiveSnapshot(QVariantList rows) {
    if (rows.isEmpty() || !active_.contains("iq")) return;
    const int id=active_["vfo"].toInt();
    for (auto& item:rows) {
        auto row=item.toMap();
        row["utc"]=iso(row["time"].toLongLong());row["vfo"]=id;row["stream"]="live";
        row["source"]="VFO "+text(vfoName(id))+" · IQ";
        if (row.contains("lat")) row["uid"]=QString::number(id)+"/"+row["kind"].toString()+"/"+row["id"].toString();
        markMissionEvent(row,true);
        item=row;
    }
    if (!archive_.append(rows)) {missed_+=rows.size();active_["telemetryError"]=archive_.error;return;}
    const auto first=rows.first().toMap().value("time").toLongLong();
    const auto last=rows.last().toMap().value("time").toLongLong();
    for (const auto& part:recentTracks_) if (part.start<=last && part.end>first)
        saveTrack(part,active_["id"].toString());
    recentTracks_.clear();
    emit eventsChanged();
}

void GeoService::collect() {
    if(!app_.engine_) return;
    const bool file=app_.playbackDuration()>0;
    QVariantList batch;
    for(int id=0;id<kMaxVfos;++id) {
        auto channel=app_.engine_->nativeChannel(id);
        if(!channel) continue;
        std::uint64_t missed=0;
        auto events=channel->takeEvents(missed);
        missed_+=missed;
        if (missed && active_.contains("iq") && id==active_["vfo"].toInt() && mounted_==channel)
            active_["missedPackets"]=qulonglong(active_.value("missedPackets").toULongLong()+missed);
        if(events.empty()) continue;
        QString kind="trunk";
        for(auto& module:radio::rxModules) if(module.kind==channel->kind) kind=module.id;
        for(auto& event:events) {
            auto row=radio::messageFields(event.message);
            row["time"]=qint64(event.utcMs);row["utc"]=iso(event.utcMs);row["kind"]=kind;
            row["source"]="VFO "+text(vfoName(id));row["vfo"]=id;row["hz"]=event.hz;row["dbfs"]=event.dbfs;
            row["estimated"]=event.estimated;row["stream"]=file ? app_.wavPath() : QString("live");
            if (file && event.playbackNs) row["fileMs"]=qint64(*event.playbackNs/1000000);
            if (row.contains("lat")) row["uid"]=QString::number(id)+"/"+kind+"/"+row["id"].toString();
            if (active_.contains("iq") && id==active_["vfo"].toInt() && mounted_==channel)
                markMissionEvent(row,false);
            batch<<row;
        }
    }
    if(!batch.isEmpty()) {
        if (!archive_.append(batch)) {
            missed_+=batch.size();
            if (active_.contains("iq")) active_["telemetryError"]=archive_.error;
        }
    }
    for(const auto& segment:app_.engine_->takeIqWindows()) {
        const auto path=QString::fromStdU16String(segment.path.u16string());
        const auto mission=active_.contains("iq") && app_.engine_->iqSession()==active_.value("iqSession").toULongLong()
                            ? active_.value("id").toString() : QString{};
        TrackSegment part{path,segment.startMs,segment.endMs};
        saveTrack(part,mission);
        // A snapshot can finish after the recorder already closed one of
        // its segments. Keep only a short tail of window descriptors.
        if (!mission.isEmpty() && !mounted_ && active_.value("decoder")=="auto") {
            while (!recentTracks_.isEmpty() && (recentTracks_.size()>=1024 ||
                   part.end-recentTracks_.first().end>10000)) recentTracks_.removeFirst();
            recentTracks_<<part;
        }
    }
    qint64 utc=0;
    if(file) {
        auto state=app_.engine_->recordedAt(app_.playbackPosition());
        if(state && state->captureUtcNs) utc=*state->captureUtcNs/1000000;
    }
    const auto path=file?app_.wavPath():QString{};
    const auto ms=file?qRound64(app_.playbackPosition()*1000):-1;
    if(utc!=replayUtc_ || path!=playbackPath_ || ms!=playbackMs_ || (file && !batch.isEmpty())) {
        playbackPath_=path;playbackMs_=ms;
        replayUtc_=utc;history_.clear();
        if(utc) {
            auto first=app_.engine_->recordedAt(0);
            firstUtc_=first && first->captureUtcNs?*first->captureUtcNs/1000000:utc-qint64(app_.playbackPosition()*1000);
            history_=track_.select(app_.wavPath())?track_.at(utc,firstUtc_):archive_.targets(utc,"live",firstUtc_);
        }
        if(file) {
            auto decoded=archive_.fileTargets(path,ms);
            for(auto& row:decoded) {
                const auto uid=row.toMap()["uid"];
                if(std::none_of(history_.begin(),history_.end(),[&](auto& e){return e.toMap()["uid"]==uid;})) history_<<row;
            }
        }
    } else if(batch.isEmpty()) return;
    emit eventsChanged();
}
void GeoService::measure(double lat,double lon) {
    if(!app_.receiveReady() || !(std::abs(lat)<=90 && std::abs(lon)<=180)) {message(uiText("请启动接收并填写有效站址"));return;}
    auto t=now();
    QVariantMap row{{"uid","sample/"+QString::number(t)},{"id",QString::number(app_.signalDbfs(),'f',1)+" dBFS"},
        {"kind","sample"},{"time",t},{"utc",iso(t)},{"hz",app_.activeFrequency()},{"dbfs",app_.signalDbfs()},
        {"lat",lat},{"lon",lon},{"stream","live"},{"source","VFO "+text(vfoName(app_.activeVfo()))}};
    if(archive_.append({row})) {message(uiText("已记录当前站址与信号强度"));emit eventsChanged();}
}

bool GeoService::tune(double hz,QString mode) {
    if(automated() || !validReceiveFrequency(hz) || app_.scanning_ || app_.daily_ || app_.pass_) {
        message(uiText("请检查频率，并先停止扫描或过境跟踪")); return false;
    }
    if(mode.isEmpty()) return app_.tuneActive(hz);
    auto index=app_.demodModes().indexOf(mode);
    return index>=0 && app_.applyActivePreset(hz,mode.toStdString(),app_.modeDefaultBandwidth(index));
}
QVariantMap GeoService::link(double lat,double lon,double destLat,double destLon,double hz,double txHeight,double rxHeight,double layerKm,double criticalMHz,QString profile) {
    if(!(std::abs(lat)<=90 && std::abs(destLat)<=90 && std::abs(lon)<=180 && std::abs(destLon)<=180 &&
         validReceiveFrequency(hz) && txHeight>=0 && rxHeight>=0 && layerKm>0 && criticalMHz>0)) return {{"error",uiText("请检查站址、天线高度和频率")}};
    constexpr double rad=std::numbers::pi/180.,earth=6371.;
    const double p=lat*rad,q=destLat*rad,d=(destLon-lon)*rad;
    const double arc=std::acos(std::clamp(std::sin(p)*std::sin(q)+std::cos(p)*std::cos(q)*std::cos(d),-1.,1.));
    const double km=earth*arc;
    if(km<.001 || arc>=std::numbers::pi-1e-8) return {{"error",uiText("请选择不同且非对跖的起止点")}};
    const double az=std::atan2(std::sin(d)*std::cos(q),std::cos(p)*std::sin(q)-std::sin(p)*std::cos(q)*std::cos(d))/rad;
    const double fspl=20*std::log10(4*std::numbers::pi*km*1000*hz/299792458.);
    const double horizon=std::sqrt(2*earth*txHeight/1000)+std::sqrt(2*earth*rxHeight/1000);
    QVariantList path;
    for(int i=0;i<=96;++i) {
        const double a=std::sin((1-i/96.)*arc),b=std::sin(i/96.*arc);
        const double x=a*std::cos(p)*std::cos(lon*rad)+b*std::cos(q)*std::cos(destLon*rad);
        const double y=a*std::cos(p)*std::sin(lon*rad)+b*std::cos(q)*std::sin(destLon*rad);
        path<<QVariantMap{{"lat",std::atan2(a*std::sin(p)+b*std::sin(q),std::hypot(x,y))/rad},{"lon",std::atan2(y,x)/rad}};
    }
    QVariantMap result{{"km",km},{"az",std::fmod(az+360,360)},{"horizon",horizon},{"loss",fspl},{"path",path}};
    const double half=arc/2;
    if(half<=std::acos(earth/(earth+layerKm))) {
        const double v=layerKm+earth*(1-std::cos(half)),h=earth*std::sin(half);
        result["muf"]=criticalMHz*std::hypot(h,v)/v;
        result["hop"]=2*std::hypot(h,v);
    }
    if(profile.trimmed().isEmpty()) return result;
    QVector<double> terrain;
    for(auto s:profile.split(QRegularExpression("[,，\\s]+"),Qt::SkipEmptyParts)) {
        bool ok=false;double value=s.toDouble(&ok);
        if(!ok || !std::isfinite(value)) return {{"error",uiText("地形剖面应为等距高程（米）")}};
        terrain<<value;
    }
    if(terrain.size()<3) return {{"error",uiText("剖面至少需要两端和一个中间高程")}};
    double clearance=1e100,worst=-1e100;
    for(int i=1;i<terrain.size()-1;++i) {
        const double f=double(i)/(terrain.size()-1),span=km*1000*f*(1-f);
        const double obstruction=terrain[i]+span*km/(2*earth)-(1-f)*(terrain.front()+txHeight)-f*(terrain.back()+rxHeight);
        clearance=std::min(clearance,-obstruction);
        worst=std::max(worst,obstruction*std::sqrt(2*hz/(299792458.*span)));
    }
    result["clearance"]=clearance;
    result["loss"]=fspl+(worst>-.78?6.9+20*std::log10(std::hypot(worst-.1,1.)+worst-.1):0.);
    return result;
}
QVariantList GeoService::loadLayer(QUrl url) {
    const auto features=QJsonDocument::fromJson(local(url)).object()["features"].toArray();
    QVariantList out;
    for(auto f:features) {
        auto g=f.toObject()["geometry"].toObject(),p=f.toObject()["properties"].toObject();
        auto shape=g["type"].toString();
        if(shape!="Point" && shape!="LineString") continue;
        auto coords=g["coordinates"].toArray();
        QJsonArray points;
        if(shape=="Point") points.append(QJsonValue(coords));
        else if(coords.size()>=2) points=coords;
        QVariantList line;
        for(auto v:points) {
            auto a=v.toArray();
            if(a.size()<2 || !(std::abs(a[0].toDouble(500))<=180 && std::abs(a[1].toDouble(500))<=90)) {line.clear();break;}
            line<<QVariantMap{{"lon",a[0].toDouble()},{"lat",a[1].toDouble()}};
        }
        if(line.isEmpty()) continue;
        auto row=line.first().toMap();
        row["uid"]="local/"+QString::number(out.size());
        row["kind"]=shape=="LineString"?"route":p["kind"].toString()=="port"?"port":"station";
        row["id"]=p["name"].toString(row["uid"].toString());
        row["source"]=QFileInfo(url.toLocalFile()).fileName();
        if(validReceiveFrequency(p["hz"].toDouble())) row["hz"]=p["hz"].toDouble();
        row["mode"]=p["mode"].toString();row["detail"]=p["description"].toString();
        row["trail"]=line;out<<row;
        if(out.size()>=5000) break;
    }
    message(uiText("已载入 %1 个台站、港口或航道").arg(out.size()));
    return out;
}
} // namespace sdrx
