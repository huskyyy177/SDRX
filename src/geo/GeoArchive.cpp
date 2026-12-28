#include "geo/GeoArchive.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>
#include <QDateTime>
#include <QMap>

namespace sdrx::geo {
Archive::Archive(const QString& path):db_(QSqlDatabase::addDatabase("QSQLITE",QUuid::createUuid().toString())) {
    db_.setDatabaseName(path);
    db_.setConnectOptions("QSQLITE_BUSY_TIMEOUT=1500");
    if(!db_.open()) { error=db_.lastError().text(); return; }
    QSqlQuery q(db_);
    for(auto sql:{"PRAGMA journal_mode=WAL","PRAGMA synchronous=NORMAL",
        "CREATE TABLE IF NOT EXISTS events(seq INTEGER PRIMARY KEY,ms INTEGER,stream TEXT,uid TEXT,payload TEXT)",
        "CREATE TABLE IF NOT EXISTS missions(id TEXT PRIMARY KEY,finished INTEGER,summary TEXT,payload TEXT)",
        "CREATE INDEX IF NOT EXISTS mission_time ON missions(finished DESC)",
        "CREATE TABLE IF NOT EXISTS mission_events(mission TEXT,seq INTEGER,PRIMARY KEY(mission,seq)) WITHOUT ROWID",
        "CREATE TABLE IF NOT EXISTS file_points(path TEXT,position INTEGER,uid TEXT,payload TEXT,PRIMARY KEY(path,position,uid)) WITHOUT ROWID",
        "CREATE INDEX IF NOT EXISTS stamp ON events(ms)",
        "CREATE INDEX IF NOT EXISTS fixes ON events(stream,ms) WHERE uid<>''"}) {
        if(!q.exec(sql)) {error=q.lastError().text();break;}
    }
}
Archive::~Archive() {
    auto name=db_.connectionName();
    db_.close(); db_={}; QSqlDatabase::removeDatabase(name);
}
bool Archive::append(const QVariantList& rows) {
    if(rows.isEmpty()) return true;
    if(!db_.transaction()) {error=db_.lastError().text();return false;}
    QSqlQuery q(db_);
    q.prepare("INSERT INTO events(ms,stream,uid,payload) VALUES(?,?,?,?)");
    QSqlQuery filePoint(db_);
    filePoint.prepare("INSERT OR REPLACE INTO file_points VALUES(?,?,?,?)");
    QSqlQuery missionPoint(db_);
    missionPoint.prepare("INSERT INTO mission_events VALUES(?,?)");
    for(const auto& row:rows) {
        const auto m=row.toMap();
        q.bindValue(0,m["time"]); q.bindValue(1,m.value("stream","live"));
        q.bindValue(2,m.value("uid",""));
        const auto json=QString::fromUtf8(QJsonDocument::fromVariant(m).toJson(QJsonDocument::Compact));
        q.bindValue(3,json);
        if(m.contains("fileMs") && m.contains("uid")) {
            filePoint.bindValue(0,m["stream"]);filePoint.bindValue(1,m["fileMs"]);
            filePoint.bindValue(2,m["uid"]);filePoint.bindValue(3,json);
            if(!filePoint.exec()) {error=filePoint.lastError().text();db_.rollback();return false;}
        }
        if(!q.exec()) { error=q.lastError().text(); db_.rollback();return false; }
        if (m.contains("mission")) {
            missionPoint.bindValue(0,m["mission"]);missionPoint.bindValue(1,q.lastInsertId());
            if (!missionPoint.exec()) {error=missionPoint.lastError().text();db_.rollback();return false;}
        }
    }
    if(!db_.commit()) { error=db_.lastError().text();db_.rollback();return false; }
    error.clear();return true;
}
bool Archive::indexMission(const QVariantMap& report) {
    QVariantMap summary;
    for (auto k:{"id","name","kind","hz","start","end","finishedUtc","state","result","iq","report","image",
                 "registered","mounted","iqBytes","packets","frames","decoder","reportError","html","targetId",
                 "identities","archivedPositions","archivedEvents","snapshotPackets","missedPackets","telemetryError","segmentTrackError"})
        if (report.contains(k)) summary[k]=report[k];
    const auto analysis=report["analysis"].toMap();
    summary["modulation"]=analysis["modulation"];
    summary["decode"]=report["decode"];
    QSqlQuery q(db_);
    q.prepare("INSERT OR REPLACE INTO missions VALUES(?,?,?,?)");
    q.addBindValue(report["id"]);q.addBindValue(report["finished"]);
    for (auto m:{&std::as_const(summary),&report})
        q.addBindValue(QString::fromUtf8(QJsonDocument::fromVariant(*m).toJson(QJsonDocument::Compact)));
    if (q.exec()) return true;
    error=q.lastError().text();return false;
}
QVariantMap Archive::mission(const QString& id) {
    QSqlQuery q(db_);
    q.prepare("SELECT payload FROM missions WHERE id=?");q.addBindValue(id);
    if (!q.exec()) {error=q.lastError().text();return {};}
    return q.next() ? QJsonDocument::fromJson(q.value(0).toByteArray()).toVariant().toMap() : QVariantMap{};
}
QVariantList Archive::recentMissions(int limit,int offset,const QString& term) {
    QSqlQuery q(db_);
    QString sql="SELECT summary FROM missions";
    if (!term.isEmpty()) sql+=" WHERE instr(lower(summary),lower(?))>0";
    q.prepare(sql+" ORDER BY finished DESC,rowid DESC LIMIT ? OFFSET ?");
    if (!term.isEmpty()) q.addBindValue(term);
    q.addBindValue(limit);q.addBindValue(offset);
    if (!q.exec()) {error=q.lastError().text();return {};}
    QVariantList rows;
    while (q.next()) rows<<QJsonDocument::fromJson(q.value(0).toByteArray()).toVariant();
    return rows;
}
QVariantList Archive::missionTargets(const QString& id,qint64 utc) {
    QSqlQuery q(db_);
    q.setForwardOnly(true);
    q.prepare("SELECT e.payload FROM mission_events m JOIN events e ON e.seq=m.seq WHERE m.mission=? "
              "AND e.uid<>'' AND e.ms BETWEEN ? AND ? ORDER BY e.ms DESC,e.seq DESC LIMIT 12000");
    q.addBindValue(id);q.addBindValue(utc-900000);q.addBindValue(utc);
    if (!q.exec()) {error=q.lastError().text();return {};}
    QVariantList points;
    while (q.next()) points<<QJsonDocument::fromJson(q.value(0).toByteArray()).toVariant();
    return reconstruct(points);
}
QVariantList Archive::missionEvents(const QString& id,int limit,int offset) {
    QSqlQuery q(db_);
    q.setForwardOnly(true);
    q.prepare("SELECT e.payload FROM mission_events m JOIN events e ON m.seq=e.seq WHERE m.mission=? ORDER BY e.ms,m.seq LIMIT ? OFFSET ?");
    q.addBindValue(id);q.addBindValue(limit);q.addBindValue(offset);
    if (!q.exec()) {error=q.lastError().text();return {};}
    QVariantList rows;
    while (q.next()) rows<<QJsonDocument::fromJson(q.value(0).toByteArray()).toVariant();
    return rows;
}
namespace {
QJsonObject feature(const QJsonObject& properties) {
    QJsonValue geometry=QJsonValue::Null;
    if (properties.contains("lat") && properties.contains("lon")) {
        QJsonArray coords{properties["lon"],properties["lat"]};
        if (properties.contains("altFt")) coords.append(properties["altFt"].toDouble()*.3048);
        else if (properties.contains("altKm")) coords.append(properties["altKm"].toDouble()*1000);
        geometry=QJsonObject{{"type","Point"},{"coordinates",coords}};
    }
    return {{"type","Feature"},{"geometry",geometry},{"properties",properties}};
}
}
// Large passes must not put all messages and a second encoded copy in RAM.
// Keep a single row in memory and commit only complete JSON documents.
void Archive::exportMission(const QString& base,QVariantMap& report) {
    QSqlQuery q(db_);
    q.setForwardOnly(true);
    q.prepare("SELECT e.payload FROM mission_events m JOIN events e ON e.seq=m.seq WHERE m.mission=? ORDER BY e.ms,m.seq");
    q.addBindValue(report.value("id"));
    if (!q.exec()) {report["telemetryError"]=q.lastError().text();return;}
    QSaveFile packets(base+".telemetry.json"),track(base+".track.geojson");
    auto append=[&](QSaveFile& file,const char* key,const QByteArray& prefix,const QByteArray& value) {
        if (report.contains(key)) return;
        const bool first=!file.isOpen();
        if ((first && !file.open(QIODevice::WriteOnly)) ||
            (first ? file.write(prefix)!=prefix.size() : file.write(",\n")!=2) ||
            file.write(value)!=value.size()) report[key]=file.errorString();
    };
    qint64 events=0,positions=0;
    while (q.next()) {
        const auto bytes=q.value(0).toByteArray();
        const auto item=QJsonDocument::fromJson(bytes).object();
        if (item.isEmpty()) {report["telemetryError"]="归档中含无效报文";return;}
        append(packets,"telemetryError","[\n",bytes);
        ++events;
        if (!item.contains("lat") || !item.contains("lon")) continue;
        append(track,"trackError","{\"type\":\"FeatureCollection\",\"features\":[\n",
               QJsonDocument(feature(item)).toJson(QJsonDocument::Compact));
        ++positions;
    }
    if (q.lastError().isValid()) {report["telemetryError"]=q.lastError().text();return;}
    auto commit=[&](QSaveFile& file,const QString& key,const QByteArray& suffix) {
        if (!file.isOpen() || report.contains(key+"Error")) return;
        if (file.write(suffix)!=suffix.size() || !file.commit()) report[key+"Error"]=file.errorString();
        else report[key]=file.fileName();
    };
    commit(packets,"telemetry","\n]\n");
    commit(track,"track","\n]}\n");
    report["archivedEvents"]=events;
    report["archivedPositions"]=positions;
}
QVariantList Archive::search(QString text,qint64 from,qint64 to,int limit,const QString& stream) {
    QSqlQuery q(db_);
    QString sql="SELECT payload FROM events WHERE ms BETWEEN ? AND ?";
    if(!text.isEmpty()) sql+=" AND instr(lower(payload),lower(?))>0";
    if(!stream.isEmpty()) sql+=" AND stream=? AND uid<>''";
    q.prepare(sql+" ORDER BY ms DESC,seq DESC LIMIT ?");
    q.addBindValue(from);q.addBindValue(to);
    if(!text.isEmpty()) q.addBindValue(text);
    if(!stream.isEmpty()) q.addBindValue(stream);
    q.addBindValue(limit);
    QVariantList rows;
    if(!q.exec()) {error=q.lastError().text();return rows;}
    while(q.next()) rows<<QJsonDocument::fromJson(q.value(0).toByteArray()).toVariant();
    return rows;
}
QVariantList Archive::fileTargets(const QString& path,qint64 ms) {
    QSqlQuery q(db_);
    q.prepare("SELECT payload FROM file_points WHERE path=? AND position BETWEEN ? AND ? ORDER BY position DESC LIMIT 12000");
    q.addBindValue(path);q.addBindValue(ms-900000);q.addBindValue(ms);
    if(!q.exec()) {error=q.lastError().text();return {};}
    QVariantList rows;
    while(q.next()) rows<<QJsonDocument::fromJson(q.value(0).toByteArray()).toVariant();
    return reconstruct(rows);
}
QVariantList Archive::targets(qint64 utc,const QString& stream,qint64 earliest) {
    const auto rows=search({},std::max(earliest,utc-900000),utc,12000,stream.isEmpty()?"live":stream);
    return reconstruct(rows);
}
QVariantList Archive::reconstruct(const QVariantList& rows) {
    QMap<QString,QVariantMap> objects;
    QMap<QString,QVariantList> trails;
    for(const auto& item:rows) {
        auto m=item.toMap();
        auto key=m["uid"].toString();
        if(!m.contains("lat") || !m.contains("lon")) continue;
        if(!objects.contains(key)) objects[key]=m;
        auto& trail=trails[key];
        if(trail.size()>=128) continue;
        QVariantMap point{{"lat",m["lat"]},{"lon",m["lon"]}};
        if(m.contains("altFt")) point["altKm"]=m["altFt"].toDouble()*.0003048;
        if(m.contains("altKm")) point["altKm"]=m["altKm"];
        if(trail.isEmpty() || trail.first()!=point) trail.prepend(point);
    }
    QVariantList out;
    for(auto it=objects.begin();it!=objects.end();++it) {
        it.value()["trail"]=trails[it.key()]; out<<it.value();
    }
    return out;
}
QString Archive::write(const QString& path,const QString& format,const QVariantList& rows) {
    QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly)) return file.errorString();
    QByteArray bytes;
    if(format=="CSV") {
        const QStringList keys=QString("utc fileMs kind id call shipType sequence analog digital hz dbfs lat lon altFt altKm speedKt course climbFpm bearing source detail raw estimated stream mission phase").split(' ');
        bytes="\xef\xbb\xbf"+keys.join(',').toUtf8()+"\r\n";
        for(auto item:rows) {
            auto m=item.toMap(); QStringList values;
            for(const auto& key:keys) {
                auto s=m[key].toString();
                if(key=="analog") s=m[key].toStringList().join(" ");
                if(!s.isEmpty() && m[key].typeId()==QMetaType::QString && QString("=+-@\t\r").contains(s.front())) s.prepend('\'');
                values<<'"'+s.replace("\"","\"\"")+'"';
            }
            bytes+=values.join(',').toUtf8()+"\r\n";
        }
    } else if(format=="GeoJSON") {
        QJsonArray features;
        for(auto item:rows) {
            features.append(feature(QJsonObject::fromVariantMap(item.toMap())));
        }
        bytes=QJsonDocument(QJsonObject{{"type","FeatureCollection"},{"features",features}}).toJson();
    } else bytes=QJsonDocument::fromVariant(rows).toJson();
    if(file.write(bytes)!=bytes.size() || !file.commit()) return file.errorString();
    return {};
}
}

namespace sdrx::geo {
namespace {
QString companion(QString path) {
    if(path.endsWith(".sigmf-meta",Qt::CaseInsensitive)) path=path.chopped(4)+"data";
    return path+".geo.jsonl";
}
constexpr qint64 maxRow=65536;
}
QString Archive::saveTrack(QString iqPath,qint64 from,qint64 end,QString mission) {
    QSqlQuery q(db_);
    q.setForwardOnly(true);
    if (mission.isEmpty()) q.prepare("SELECT payload FROM events WHERE stream='live' AND uid<>'' AND ms>=? AND ms<? ORDER BY ms,seq");
    else {
        q.prepare("SELECT e.payload FROM mission_events m JOIN events e ON e.seq=m.seq WHERE m.mission=? "
                  "AND e.uid<>'' AND e.ms>=? AND e.ms<? ORDER BY e.ms,e.seq");
        q.addBindValue(mission);
    }
    q.addBindValue(from);q.addBindValue(end);
    if(!q.exec()) return q.lastError().text();
    if(!q.next()) return {};
    QSaveFile file(companion(iqPath));
    if(!file.open(QIODevice::WriteOnly)) return file.errorString();
    do {
        auto m=QJsonDocument::fromJson(q.value(0).toByteArray()).object();
        // Do not export unrelated packet payloads or local file paths with a track.
        m.remove("raw");m.remove("recording");m.remove("stream");m.remove("detail");
        auto bytes=QJsonDocument(m).toJson(QJsonDocument::Compact)+'\n';
        if(bytes.size()>=maxRow || file.write(bytes)!=bytes.size()) return "无法写入轨迹文件";
    } while(q.next());
    if(q.lastError().isValid()) return q.lastError().text();
    if(!file.commit()) return file.errorString();
    return {};
}
bool TrackReader::select(QString iqPath) {
    auto path=companion(iqPath);
    if(file_.isOpen() && file_.fileName()==path) return true;
    file_.close();points_.clear();cursor_=next_=0;
    file_.setFileName(path);
    return file_.open(QIODevice::ReadOnly);
}
QVariantList TrackReader::at(qint64 utc,qint64 first) {
    if(!file_.isOpen()) return {};
    const auto from=std::max(first,utc-900000);
    if(!cursor_ || utc<cursor_ || utc-cursor_>900000) {
        points_.clear();
        // Seek by UTC across variable-length chronological JSON lines. Keep
        // the preceding boundary, then scan forward to the requested point.
        qint64 low=0,high=file_.size();
        while(high-low>maxRow*2) {
            const auto mid=low+(high-low)/2;
            if(!file_.seek(mid)) break;
            file_.readLine(maxRow);
            auto item=QJsonDocument::fromJson(file_.readLine(maxRow)).object();
            if(item["time"].toInteger()<from) low=file_.pos();
            else high=mid;
        }
        next_=low;
    }
    cursor_=utc;
    file_.seek(next_);
    while(!file_.atEnd()) {
        const auto bytes=file_.readLine(maxRow);
        if(bytes.isEmpty()) break;
        const auto obj=QJsonDocument::fromJson(bytes).object();
        const auto ms=obj["time"].toInteger();
        if(ms>utc) break;
        next_=file_.pos();
        if(ms<from || !obj["uid"].isString() || !obj["id"].isString() || !obj["kind"].isString() ||
           std::abs(obj["lat"].toDouble(999))>90 || std::abs(obj["lon"].toDouble(999))>180) continue;
        auto row=obj.toVariantMap();
        for(auto key:{"hz","dbfs","altFt","altKm","speedKt","course","climbFpm","bearing"})
            if(!obj[key].isDouble()) row.remove(key);
        points_.prepend(row);
        if(points_.size()>12000) points_.removeLast();
    }
    while(!points_.isEmpty() && points_.last().toMap()["time"].toLongLong()<from) points_.removeLast();
    return Archive::reconstruct(points_);
}
}
