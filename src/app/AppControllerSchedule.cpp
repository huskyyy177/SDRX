#include "app/AppController.h"
#include "radio/Navigation.h"
#include <QDir>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUrlQuery>
#include <QSaveFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
namespace sdrx {
namespace {
QVariantList parseDownlinks(const QByteArray& data, unsigned norad) {
    QVariantList result;
    for (const auto item : QJsonDocument::fromJson(data).array()) {
        const auto row = item.toObject();
        const auto hz = row["downlink_low"].toDouble();
        if (row["norad_cat_id"].toInt() != int(norad) || !row["alive"].toBool() || !validReceiveFrequency(hz)) continue;
        result << QVariantMap{{"hz",hz},{"label",QString("%1 MHz · %2 · %3").arg(hz/1e6,0,'f',6)
            .arg(row["mode"].toString(), row["description"].toString().left(120))}};
    }
    return result;
}
}
void AppController::fetchAptOrbit(unsigned norad, const QString& utc) {
    const auto serial = ++orbitRequest_;
    const auto epoch = QDateTime::fromString(utc.trimmed(),Qt::ISODateWithMs);
    if (!norad || norad>99999 || !epoch.isValid() || epoch.timeSpec()==Qt::LocalTime) {
        emit aptOrbitReady(norad,utc,{{"error",uiText("请输入卫星编号及含时区的首行时间")}}); return;
    }
    const auto cachePath=QDir(configDirectory_).filePath(QString("orbit-%1-%2.tle").arg(norad).arg(epoch.toMSecsSinceEpoch()));
    QFile cache(cachePath);
    if (cache.open(QIODevice::ReadOnly) && cache.size()<512) {
        auto match=radio::matchTleEpoch(QString::fromLatin1(cache.readAll()),norad,epoch);
        if (match.contains("tle")) { emit aptOrbitReady(norad,utc,match); return; }
    }
    QUrl url("https://satchecker.cps.iau.org/tools/get-nearest-tle/");
    QUrlQuery query;
    query.addQueryItem("id",QString::number(norad)); query.addQueryItem("id_type","catalog");
    query.addQueryItem("epoch",QString::number(2440587.5+epoch.toMSecsSinceEpoch()/86400000.,'f',9));
    url.setQuery(query);
    auto network=new QNetworkAccessManager(this);
    QNetworkRequest req(url); req.setTransferTimeout(30000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::SameOriginRedirectPolicy);
    auto reply=network->get(req); reply->setReadBufferSize(65537);
    connect(reply,&QNetworkReply::readyRead,reply,[reply]{if (reply->bytesAvailable()>65536) reply->abort();});
    connect(reply,&QNetworkReply::finished,this,[=,this]{
        network->deleteLater(); if (serial!=orbitRequest_) return;
        QString archive;
        for (const auto envelope:QJsonDocument::fromJson(reply->readAll()).array())
            for (const auto item:envelope.toObject()["orbital_data"].toArray()) {
                const auto row=item.toObject(); if (row["satellite_id"].toInt()!=int(norad)) continue;
                archive+=row["tle_line1"].toString()+'\n'+row["tle_line2"].toString()+'\n';
            }
        auto result=radio::matchTleEpoch(archive,norad,epoch);
        if (reply->error()!=QNetworkReply::NoError) result={{"error",uiText("历史星历查询失败")+QStringLiteral(" · ")+reply->errorString()}};
        else if (result.contains("tle")) {
            const auto pair=result["tle"].toString().toLatin1(); QSaveFile saved(cachePath);
            if (saved.open(QIODevice::WriteOnly) && saved.write(pair)==pair.size()) saved.commit();
        }
        emit aptOrbitReady(norad,utc,result);
    });
}
void AppController::fetchDownlinks(unsigned norad) {
    if (catalogBusy_ || norad==0 || norad>999999999) return;
    const auto cachePath=QDir(configDirectory_).filePath(QString("satnogs-%1.json").arg(norad));
    QFile cache(cachePath);
    downlinks_.clear();
    if (cache.open(QIODevice::ReadOnly) && cache.size()<=2*1024*1024) downlinks_=parseDownlinks(cache.readAll(),norad);
    auto network = new QNetworkAccessManager(this);
    QNetworkRequest request(QUrl(QStringLiteral("https://db.satnogs.org/api/transmitters/?satellite__norad_cat_id=%1&alive=true&format=json").arg(norad)));
    request.setTransferTimeout(12000); request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::SameOriginRedirectPolicy);
    auto reply=network->get(request); reply->setReadBufferSize(2*1024*1024+1);
    connect(reply,&QNetworkReply::readyRead,reply,[reply]{if (reply->bytesAvailable()>2*1024*1024) reply->abort();});
    catalogBusy_=true; catalogStatus_=uiText("正在查询 SatNOGS"); emit satelliteCatalogChanged();
    connect(reply,&QNetworkReply::finished,this,[this,reply,network,norad,cachePath]{
        catalogBusy_=false; const auto data=reply->readAll();
        if (reply->error()==QNetworkReply::NoError && QJsonDocument::fromJson(data).isArray()) {
            downlinks_=parseDownlinks(data,norad);
            QSaveFile saved(cachePath);
            if (saved.open(QIODevice::WriteOnly) && saved.write(data)==data.size()) saved.commit();
            catalogStatus_=uiText("SatNOGS DB · NORAD %1 · %2 条下行记录").arg(norad).arg(downlinks_.size());
        } else catalogStatus_=uiText("SatNOGS 查询失败 · 本地缓存 %1 条").arg(downlinks_.size());
        emit satelliteCatalogChanged(); network->deleteLater();
    });
}
void AppController::lookupTarget(const QString& kind,const QString& id,const QString& callsign) {
    const bool air=kind=="adsb";
    const QString key=id.trimmed().toUpper(), call=callsign.trimmed().toUpper();
    static const QRegularExpression hex("^[0-9A-F]{6}$"),mmsi("^[0-9]{9}$"),flight("^[A-Z0-9]{2,10}$");
    if (air ? !hex.match(key).hasMatch() : kind!="ais" || !mmsi.match(key).hasMatch()) return;
    const bool route=air && flight.match(call).hasMatch();
    const QString cachePath=QDir(configDirectory_).filePath("reference-"+kind+"-"+key+(route ? "-"+call : "")+".json");
    const auto serial=++detailRequest_;
    auto network=new QNetworkAccessManager(this);
    QUrl url(air ? "https://api.adsbdb.com/v0/aircraft/"+key : "https://meri.digitraffic.fi/api/port-call/v1/vessel-details");
    QUrlQuery query;
    if (!air) query.addQueryItem("mmsi",key);
    if (route) query.addQueryItem("callsign",call);
    url.setQuery(query);
    QNetworkRequest req(url); req.setTransferTimeout(10000); req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::SameOriginRedirectPolicy);
    if (!air) { req.setRawHeader("Digitraffic-User","SDRX/Receiver"); req.setRawHeader("Accept","application/json"); }
    auto reply=network->get(req); reply->setReadBufferSize(262145);
    connect(reply,&QNetworkReply::readyRead,reply,[reply]{if(reply->bytesAvailable()>262144) reply->abort();});
    QFile cached(cachePath); targetDetails_.clear();
    if (cached.open(QIODevice::ReadOnly) && cached.size()<=65536) targetDetails_=QJsonDocument::fromJson(cached.readAll()).object().toVariantMap();
    targetDetails_.insert("id",key); targetDetails_.insert("call",call); targetDetails_.insert("busy",true); emit targetDetailsChanged();
    connect(reply,&QNetworkReply::finished,this,[=,this]{
        network->deleteLater(); if (serial!=detailRequest_) return;
        const auto doc=QJsonDocument::fromJson(reply->readAll()); QStringList fields; QString photo;
        auto append=[&](const QString& v){if (!v.isEmpty()) fields<<v.left(160);};
        if (reply->error()==QNetworkReply::NoError && air) {
            const auto data=doc.object()["response"].toObject(), a=data["aircraft"].toObject();
            if (a["mode_s"].toString().compare(key,Qt::CaseInsensitive)==0) {
                append(a["registration"].toString()); append(a["type"].toString()); append(a["registered_owner"].toString());
                const auto route=data["flightroute"].toObject();
                const auto dep=route["origin"].toObject()["iata_code"].toString(),arr=route["destination"].toObject()["iata_code"].toString();
                if (!dep.isEmpty() && !arr.isEmpty()) append(dep+" → "+arr);
                QUrl image(a["url_photo"].toString());
                if (image.scheme()=="https" && image.userInfo().isEmpty() && !image.host().isEmpty()) photo=image.toString();
            }
        } else if (reply->error()==QNetworkReply::NoError && !air) {
            auto rows=doc.array(); if (doc.isObject()) rows.append(doc.object());
            for (const auto value:rows) {
                const auto row=value.toObject(); if (row["mmsi"].toVariant().toString()!=key) continue;
                append(row["name"].toString()); append(row["vesselRegistration"].toObject()["nationality"].toString());
                const auto ton=row["vesselDimensions"].toObject()["grossTonnage"].toVariant().toString(); if (!ton.isEmpty()) append(ton+" GT");
                break;
            }
        }
        if (!fields.isEmpty()) {
            targetDetails_={{"id",key},{"call",call},{"text",fields.join(" · ")},{"photo",photo},{"source",air ? "adsbdb" : "Fintraffic / Digitraffic (CC BY 4.0)"},{"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
            QSaveFile cache(cachePath); auto data=QJsonDocument::fromVariant(targetDetails_).toJson(QJsonDocument::Compact);
            if (cache.open(QIODevice::WriteOnly) && cache.write(data)==data.size()) cache.commit();
        } else targetDetails_.insert("status",reply->error()==QNetworkReply::NoError ? uiText("数据库没有匹配记录") : uiText("资料查询失败"));
        targetDetails_.insert("busy",false); emit targetDetailsChanged();
    });
}
void AppController::initSchedules() {
    QFile cache(QDir(configDirectory_).filePath("broadcast-eibi.csv"));
    if (cache.open(QIODevice::ReadOnly) && cache.size()<=(8<<20) && broadcasts_.parse(cache.readAll()))
        scheduleStatus_=uiText("本地时刻表缓存 · %1").arg(QFileInfo(cache).lastModified().toString(Qt::ISODate));
    connect(&broadcastClock_,&QTimer::timeout,this,[this]{if(broadcasts_.size()) emit bandPlanChanged();});
    connect(this,&AppController::tuningChanged,this,[this]{if(broadcasts_.size() || !nearby_->view().isEmpty()) emit bandPlanChanged();});
    broadcastClock_.start(10000);
}
bool AppController::saveSchedule(const QByteArray& bytes,const QString& description) {
    BroadcastSchedule parsed; QSaveFile cache(QDir(configDirectory_).filePath("broadcast-eibi.csv"));
    if (!parsed.parse(bytes) || !cache.open(QIODevice::WriteOnly) || cache.write(bytes)!=bytes.size() || !cache.commit()) {
        scheduleStatus_=uiText("时刻表无效或无法保存；保留原缓存"); emit bandPlanChanged(); return false;
    }
    broadcasts_=std::move(parsed); scheduleStatus_=QString("%1 · %2 · %3 UTC").arg(description).arg(broadcasts_.size()).arg(QDateTime::currentDateTimeUtc().toString("yyyy-MM-dd HH:mm"));
    emit bandPlanChanged(); return true;
}
bool AppController::importBroadcastSchedule(const QUrl& url) {
    QFile file(url.toLocalFile());
    if (fetchingSchedule_ || !url.isLocalFile() || !file.open(QIODevice::ReadOnly) || file.size()>8*1024*1024) return false;
    return saveSchedule(file.readAll(),file.fileName());
}
void AppController::fetchBroadcastSchedule(bool mirror) {
    if (fetchingSchedule_) return;
    auto manager=new QNetworkAccessManager(this);
    const auto season=BroadcastSchedule::season(QDateTime::currentDateTimeUtc().date());
    const auto url=mirror ? QStringLiteral("https://raw.githubusercontent.com/cdburgess75/SkyWave/data/sked-%1.csv") : QStringLiteral("https://www.eibispace.de/dx/sked-%1.csv");
    QNetworkRequest req(QUrl(url.arg(season)));
    req.setTransferTimeout(15000); req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::SameOriginRedirectPolicy);
    auto reply=manager->get(req); reply->setReadBufferSize((8<<20)+1);
    fetchingSchedule_=true; scheduleStatus_=uiText("正在下载 EiBi 时刻表"); emit bandPlanChanged();
    connect(reply,&QIODevice::readyRead,reply,[reply]{ if(reply->bytesAvailable()>(8<<20)) reply->abort(); });
    connect(reply,&QNetworkReply::finished,this,[this,reply,manager,season,mirror]{
        fetchingSchedule_=false;
        if (reply->error()==QNetworkReply::NoError && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200)
            saveSchedule(reply->readAll(),(mirror ? QStringLiteral("EiBi (SkyWave) ") : QStringLiteral("EiBi "))+season.toUpper());
        else { scheduleStatus_=uiText("更新失败，保留原缓存：%1").arg(reply->errorString()); emit bandPlanChanged(); }
        manager->deleteLater();
    });
}
}
