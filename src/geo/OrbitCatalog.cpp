#include "geo/OrbitCatalog.h"
#include "radio/Navigation.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <Tle.h>
#include <cmath>
#include <QTimeZone>
#include <numbers>

namespace sdrx::geo {
namespace {
QString omm(const QJsonObject& obj) {
    static const QStringList keys=QString("OBJECT_NAME OBJECT_ID EPOCH MEAN_MOTION ECCENTRICITY INCLINATION RA_OF_ASC_NODE ARG_OF_PERICENTER MEAN_ANOMALY EPHEMERIS_TYPE CLASSIFICATION_TYPE NORAD_CAT_ID ELEMENT_SET_NO REV_AT_EPOCH BSTAR MEAN_MOTION_DOT MEAN_MOTION_DDOT").split(' ');
    if (obj["TIME_SYSTEM"].toString("UTC")!="UTC" || obj["CENTER_NAME"].toString("EARTH")!="EARTH" ||
        obj["REF_FRAME"].toString("TEME")!="TEME" || obj["MEAN_ELEMENT_THEORY"].toString("SGP4")!="SGP4") return {};
    QStringList fields;
    for (const auto& k:keys) {
        auto v=obj[k].toVariant().toString().trimmed();
        if (k=="EPOCH" && v.endsWith('Z')) v.chop(1);
        if (k=="OBJECT_NAME") v.replace(',', ' ');
        if (v.contains(',') || v.contains('\n') || v.contains('\r')) return {};
        if (v.isEmpty() && (k=="REV_AT_EPOCH" || k=="MEAN_MOTION_DDOT" || k=="MEAN_MOTION_DOT")) v="0";
        fields<<v;
    }
    return "OMM,"+fields.join(',');
}
}
QVariantList elements(const QByteArray& data) {
    QStringList candidates;
    auto doc=QJsonDocument::fromJson(data);
    if (doc.isArray() || doc.isObject()) {
        for (const auto obj:doc.isArray()?doc.array():QJsonArray{doc.object()}) candidates<<omm(obj.toObject());
    } else {
        const auto lines=QString::fromUtf8(data).split('\n');
        QString name;
        for(int i=0;i<lines.size();++i) {
            auto s=lines[i].trimmed();
            if(s.isEmpty() || s.startsWith('#')) continue;
            if(s.startsWith("1 ") && i+1<lines.size() && lines[i+1].startsWith("2 ")) {
                candidates<<name+s+'\n'+lines[++i].trimmed(); name.clear();
            } else if(s.startsWith("OMM,")) candidates<<s;
            else name=(s.startsWith("0 ")?s.mid(2):s)+'\n';
        }
    }
    QMap<int,QVariantMap> catalog;
    for (const auto& s:candidates) {
        if(s.isEmpty() || s.size()>2048) continue;
        try {
            const auto tle=radio::parseElements(s);
            const int id=int(tle.NoradNumber());
            const auto epoch=tle.Epoch().Ticks();
            if(id<=0 || (catalog.contains(id) && catalog[id]["epoch"].toLongLong()>=epoch)) continue;
            auto title=QString::fromStdString(tle.Name());
            catalog[id]={{"norad",id},{"epoch",qint64(epoch)},{"label",QString::number(id)+"  "+title},{"tle",s}};
        } catch(const std::exception&) {}
    }
    QVariantList result;
    for (const auto& item:catalog) result<<item;
    return result;
}
QVariantMap forecast(const QString& orbit,double lat,double lon,double hz,QDateTime start,int days) {
    QVariantList passes;
    const auto end=start.addDays(days==7?7:1);
    auto cursor=start;
    QVariantMap result;
    while(cursor<end) {
        auto p=radio::satellitePosition(orbit,lat,lon,hz,cursor,true);
        if(p.contains("error")) return p;
        if(cursor==start) result=p;
        const auto path=p["passPath"].toList();
        if(path.isEmpty()) { cursor=cursor.addDays(1); continue; }
        const auto first=path.first().toMap()["time"].toLongLong();
        if(first>=end.toMSecsSinceEpoch()) break;
        if(p["passInProgress"].toBool()) p.remove("aos");
        p.insert("start",first);
        p.insert("end",p["los"].isValid()?path.last().toMap()["time"].toLongLong():0);
        p.remove("track");
        passes<<p;
        if(!p["end"].toLongLong()) break;
        cursor=QDateTime::fromMSecsSinceEpoch(p["end"].toLongLong(),QTimeZone::UTC).addSecs(1);
    }
    result["passes"]=passes;
    return result;
}
QVariantList footprint(double lat,double lon,double altitudeKm) {
    if (!(altitudeKm>0 && std::abs(lat)<=90 && std::abs(lon)<=180)) return {};
    constexpr double rad=std::numbers::pi/180;
    const double d=std::acos(6371./(6371.+altitudeKm)), p=lat*rad;
    QVariantList out;
    for(int i=0;i<=360;i+=3) {
        const double b=i*rad;
        const double a=std::asin(std::clamp(std::sin(p)*std::cos(d)+std::cos(p)*std::sin(d)*std::cos(b),-1.,1.));
        const double l=lon+std::atan2(std::sin(b)*std::sin(d)*std::cos(p),std::cos(d)-std::sin(p)*std::sin(a))/rad;
        out<<QVariantMap{{"lat",a/rad},{"lon",std::remainder(l,360.)}};
    }
    return out;
}
}
