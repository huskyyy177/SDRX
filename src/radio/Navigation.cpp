#include "radio/Navigation.h"
#include "core/Types.h"
#include <CoordTopocentric.h>
#include <Observer.h>
#include <SGP4.h>
#include <SolarPosition.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sdrx::radio {
namespace {
constexpr double deg=kPi/180.;
libsgp4::DateTime date(const QDateTime& input) {
    auto utc=input.toUTC(); auto d=utc.date(); auto t=utc.time();
    return {d.year(),d.month(),d.day(),t.hour(),t.minute(),t.second(),t.msec()*1000};
}
bool validSite(double lat,double lon) { return std::abs(lat)<=90 && std::abs(lon)<=180; }
QVariantMap angles(const libsgp4::CoordTopocentric& a) { return {{"az",a.azimuth/deg},{"el",a.elevation/deg},{"km",a.range}}; }
bool validLine(std::string_view line,char number) {
    if (line.size()!=69 || line[0]!=number || line[1]!=' ' || line[68]<'0' || line[68]>'9') return false;
    unsigned sum=0;
    for (auto c:line.substr(0,68)) { if (c>='0' && c<='9') sum+=c-'0'; else if (c=='-') ++sum; }
    return sum%10==unsigned(line[68]-'0');
}
libsgp4::Tle parseOrbit(const QString& text) {
    if (text.startsWith("OMM,")) return libsgp4::Tle::FromCsv(text.mid(4).toStdString());
    const auto lines = text.trimmed().split('\n', Qt::SkipEmptyParts);
    if (lines.size() != 2 && lines.size() != 3)
        throw std::invalid_argument("请输入同一颗卫星的两行 TLE，可含名称行");
    const auto one = lines[lines.size()-2].trimmed().toStdString();
    const auto two = lines.last().trimmed().toStdString();
    if (!validLine(one,'1') || !validLine(two,'2') || one.substr(2,5) != two.substr(2,5))
        throw std::invalid_argument("TLE 行号、编号或校验和有误");
    if (lines.size()==3) return {lines.first().trimmed().toStdString(),one,two};
    return {one,two};
}

}
libsgp4::Tle parseElements(const QString& text) { return parseOrbit(text); }
QVariantMap matchTleEpoch(const QString& archive, unsigned norad, const QDateTime& utc) {
    if (!utc.isValid() || utc.timeSpec()==Qt::LocalTime || !norad) return {{"error","请输入卫星编号及含时区的首行时间"}};
    const auto lines = archive.split('\n');
    double nearest = std::numeric_limits<double>::infinity();
    QVariantMap result;
    for (qsizetype j=0; j+1<lines.size(); ++j) {
        const auto one = lines[j].trimmed();
        if (!one.startsWith("1 ") || one.mid(2,5).toUInt()!=norad) continue;
        const auto pair = one + '\n' + lines[j+1].trimmed();
        try {
            const auto tle = parseOrbit(pair);
            const double days = (date(utc)-tle.Epoch()).TotalDays();
            if (std::abs(days)>=nearest) continue;
            nearest=std::abs(days); result={{"tle",pair},{"ageDays",days}};
        } catch (const std::exception&) { continue; }
    }
    if (result.isEmpty()) result.insert("error","文件中没有这颗卫星的有效 TLE");
    return result;
}
QPointF subsolarPoint(const QDateTime& utc) {
    const auto sun = libsgp4::SolarPosition().FindPosition(date(utc)).ToGeodetic();
    return {sun.longitude / deg, sun.latitude / deg};
}
AptSwath aptSwath(const QString& text, const QDateTime& firstLineUtc, int lines) {
    if (!firstLineUtc.isValid() || lines < 2 || lines > 4096)
        throw std::invalid_argument("需要有效的首行 UTC 和 2 至 4096 行 APT 图像");
    const auto tle = parseOrbit(text);
    const auto start = date(firstLineUtc);
    libsgp4::SGP4 orbit(tle);
    AptSwath swath;
    swath.rows = 1 + (lines + 15) / 16;
    swath.points.reserve(swath.rows * AptSwath::columns);
    const double a = libsgp4::kXKMPER, b = a * (1 - libsgp4::kF);
    const auto ellipsoidDot = [a,b](const libsgp4::Vector& l, const libsgp4::Vector& r) {
        return (l.x*r.x + l.y*r.y)/(a*a) + l.z*r.z/(b*b);
    };
    for (int row = 0; row < swath.rows; ++row) {
        // UTC locates the first line centre. Mesh boundaries lie half a line
        // outside the first and last pixel centres, at two lines per second.
        const auto t = start.AddSeconds((double(lines)*row/(swath.rows-1) - .5) * .5);
        const auto position = orbit.FindPosition(t);
        const auto sat = position.Position(), velocity = position.Velocity();
        const auto sub = position.ToGeodetic();
        const double az = std::atan2(sat.y,sat.x);
        libsgp4::Vector up(std::cos(sub.latitude)*std::cos(az), std::cos(sub.latitude)*std::sin(az), std::sin(sub.latitude));
        libsgp4::Vector right(velocity.y*up.z - velocity.z*up.y, velocity.z*up.x - velocity.x*up.z, velocity.x*up.y - velocity.y*up.x);
        const double scale = right.Magnitude();
        for (int column = 0; column < AptSwath::columns; ++column) {
            const double scan = 55.37*deg*(1. - 2.*column/(AptSwath::columns-1));
            const double lateral = std::sin(scan)/scale, nadir = -std::cos(scan);
            libsgp4::Vector ray(nadir*up.x + lateral*right.x, nadir*up.y + lateral*right.y, nadir*up.z + lateral*right.z);
            const double aa = ellipsoidDot(ray,ray), bb = ellipsoidDot(sat,ray);
            const double disc = bb*bb - aa*(ellipsoidDot(sat,sat)-1.);
            if (!(disc >= 0 && bb < 0)) throw std::invalid_argument("星历高度与 APT 扫描范围不匹配");
            const double distance = (-bb-std::sqrt(disc))/aa;
            libsgp4::Vector hit(sat.x+distance*ray.x,sat.y+distance*ray.y,sat.z+distance*ray.z);
            const auto geo = libsgp4::Eci(t,hit).ToGeodetic();
            swath.points.emplace_back(geo.longitude/deg, geo.latitude/deg);
        }
    }
    return swath;
}
std::optional<PassCommand> PassTuning::update(double nominal, double elevation, double doppler) {
    if (!(elevation > 0)) { above_ = false; return {}; }
    const double frequency = std::round(nominal + doppler);
    if (!validReceiveFrequency(frequency) || (above_ && previous_ == frequency)) return {};
    const bool acquire = !above_;
    above_ = true;
    previous_ = frequency;
    return PassCommand{acquire, frequency};
}
QVariantMap terrestrialLook(double siteLat,double siteLon,double targetLat,double targetLon,double heightMetres) {
    if (!validSite(siteLat,siteLon) || !validSite(targetLat,targetLon) || !(heightMetres>=-500 && heightMetres<=30000)) return {};
    const auto position=[](double lat,double lon,double metres) {
        const double s=std::sin(lat*deg),c=std::cos(lat*deg);
        const double e2=libsgp4::kF*(2-libsgp4::kF);
        const double normal=libsgp4::kXKMPER/std::sqrt(1-e2*s*s), h=metres/1000.;
        return libsgp4::Vector((normal+h)*c*std::cos(lon*deg),(normal+h)*c*std::sin(lon*deg),(normal*(1-e2)+h)*s);
    };
    const auto delta=position(targetLat,targetLon,heightMetres)-position(siteLat,siteLon,0);
    if (delta.Magnitude()<.001) return {};
    const double lat=siteLat*deg,lon=siteLon*deg;
    const double east=-std::sin(lon)*delta.x+std::cos(lon)*delta.y;
    const double radial=std::cos(lon)*delta.x+std::sin(lon)*delta.y;
    const double north=std::cos(lat)*delta.z-std::sin(lat)*radial;
    const double up=std::cos(lat)*radial+std::sin(lat)*delta.z;
    return {{"az",std::fmod(std::atan2(east,north)/deg+360.,360.)},{"el",std::atan2(up,std::hypot(east,north))/deg},{"km",delta.Magnitude()}};
}
QVariantMap skyPosition(const QString& object,double lat,double lon,double ra,double dec,const QDateTime& utc) {
    if (!validSite(lat,lon) || !utc.isValid()) return {{"error","请检查观测站坐标和时间"}};
    auto at=date(utc); libsgp4::Observer site(lat,lon,0);
    if (object=="sun") return angles(site.GetLookAngle(libsgp4::SolarPosition().FindPosition(at)));
    double days=utc.toMSecsSinceEpoch()/86400000.0-10957.5;
    double sidereal=std::remainder((280.46061837+360.98564736629*days+lon)*deg,kTwoPi);
    double distance=1e12;
    if (object=="moon") {
        // Low-precision lunar ephemeris, including the largest longitude/latitude terms.
        auto argument=[&](double value,double motion){return std::remainder((value+motion*days)*deg,kTwoPi);};
        double L=argument(218.316,13.176396), M=argument(134.963,13.064993), D=argument(297.850,12.190749), F=argument(93.272,13.229350), S=argument(357.529,.9856003);
        double lambda=L+deg*(6.289*std::sin(M)+1.274*std::sin(2*D-M)+.658*std::sin(2*D)+.214*std::sin(2*M)-.186*std::sin(S)-.114*std::sin(2*F));
        double beta=deg*(5.128*std::sin(F)+.28*std::sin(M+F)+.277*std::sin(M-F)+.173*std::sin(2*D-F));
        double e=(23.4393-.00000036*days)*deg;
        ra=std::atan2(std::sin(lambda)*std::cos(e)-std::tan(beta)*std::sin(e),std::cos(lambda))/(15*deg);
        dec=std::asin(std::sin(beta)*std::cos(e)+std::cos(beta)*std::sin(e)*std::sin(lambda))/deg;
        distance=385001-20905*std::cos(M)-3699*std::cos(2*D-M)-2956*std::cos(2*D);
    } else if (object!="star" || !(ra>=0 && ra<24 && std::abs(dec)<=90)) return {{"error","赤经为 0–24 小时，赤纬为 −90° 至 +90°"}};
    double h=sidereal-ra*15*deg, eq=dec*deg, phi=lat*deg;
    double east=-std::cos(eq)*std::sin(h), north=std::sin(eq)*std::cos(phi)-std::cos(eq)*std::cos(h)*std::sin(phi);
    double up=std::sin(eq)*std::sin(phi)+std::cos(eq)*std::cos(h)*std::cos(phi)-6378.137/distance;
    return {{"az",std::fmod(std::atan2(east,north)/deg+360.,360.)},{"el",std::atan2(up,std::hypot(north,east))/deg}};
}
QVariantMap satellitePosition(const QString& text,double lat,double lon,double downlink,const QDateTime& utc,bool forecast) {
    if (!validSite(lat,lon) || !validReceiveFrequency(downlink) || !utc.isValid()) return {{"error","请检查观测站坐标、下行频率和 UTC"}};
    try {
        const auto tle = parseOrbit(text);
        libsgp4::SGP4 orbit(tle); libsgp4::Observer site(lat,lon,0);
        auto start=date(utc); auto pos=orbit.FindPosition(start); auto look=site.GetLookAngle(pos); auto sub=pos.ToGeodetic();
        auto result=angles(look); result.insert("lat",sub.latitude/deg); result.insert("lon",sub.longitude/deg); result.insert("alt",sub.altitude);
        result.insert("doppler",-downlink*look.rangeRate/299792.458); result.insert("age",(start-tle.Epoch()).TotalDays());
        const QString name=QString::fromStdString(tle.Name());
        result.insert("name",name.isEmpty() || name==QString::number(tle.NoradNumber()) ? QString("NORAD %1").arg(tle.NoradNumber()) : name);
        if (forecast) {
            const double period=86400./tle.MeanMotion();
            QVariantList orbitPath;
            for (int i=0;i<=90;++i) {
                const auto geo=orbit.FindPosition(start.AddSeconds(period*i/90.)).ToGeodetic();
                orbitPath.append(QVariantMap{{"lat",geo.latitude/deg},{"lon",geo.longitude/deg},{"altKm",geo.altitude}});
            }
            result.insert("track",orbitPath);
            QVariantList pass; bool finishedPass=false;
            const auto addPassSample=[&](int t,double az,double el) {
                pass.append(QVariantMap{{"doppler",-downlink*site.GetLookAngle(orbit.FindPosition(start.AddSeconds(t))).rangeRate/299792.458},{"az",az/deg},{"el",std::max(0.,el/deg)},{"time",utc.addSecs(t).toMSecsSinceEpoch()}});
            };
            bool above=look.elevation>0; bool gotLos=false,gotAos=false;
            result.insert("passInProgress",above);
            for (int t=0;t<=86400;t+=30) {
                auto eci=orbit.FindPosition(start.AddSeconds(t)); auto sample=site.GetLookAngle(eci);
                bool now=sample.elevation>0;
                if (now!=above && ((now && !gotAos) || (!now && !gotLos))) {
                    int lo=std::max(0,t-30),hi=t;
                    while (hi-lo>1) { int mid=(hi+lo)/2; bool up=site.GetLookAngle(orbit.FindPosition(start.AddSeconds(mid))).elevation>0; if (up==now) hi=mid; else lo=mid; }
                    result.insert(now?"aos":"los",utc.addSecs(hi).toUTC().toString(Qt::ISODate));
                    if (!finishedPass) {
                        const auto cross=site.GetLookAngle(orbit.FindPosition(start.AddSeconds(hi)));
                        addPassSample(hi,cross.azimuth,0);
                        if (!now) finishedPass=true;
                    }
                    if (now) gotAos=true; else gotLos=true;
                }
                if (now && !finishedPass && (pass.isEmpty() || pass.last().toMap().value("time").toLongLong()!=utc.addSecs(t).toMSecsSinceEpoch()))
                    addPassSample(t,sample.azimuth,sample.elevation);
                above=now; if (gotLos && gotAos) break;
            }
            if (!pass.isEmpty()) {
                auto best=std::max_element(pass.cbegin(),pass.cend(),[](const QVariant& a,const QVariant& b) {
                    return a.toMap().value("el").toDouble()<b.toMap().value("el").toDouble();
                });
                auto peak=best->toMap();
                const qint64 first=pass.first().toMap().value("time").toLongLong();
                const qint64 last=pass.last().toMap().value("time").toLongLong();
                const qint64 coarse=peak.value("time").toLongLong();
                for (qint64 ms=std::max(first,coarse-30000);ms<=std::min(last,coarse+30000);ms+=1000) {
                    const auto point=site.GetLookAngle(orbit.FindPosition(start.AddSeconds((ms-utc.toMSecsSinceEpoch())/1000.)));
                    if (point.elevation/deg>peak.value("el").toDouble()) peak={{"az",point.azimuth/deg},{"el",point.elevation/deg},{"time",ms}};
                }
                result.insert("peak",peak);
            }
            result.insert("passPath",pass);
        }
        return result;
    } catch (const std::exception& e) { return {{"error",QString::fromUtf8(e.what())}}; }
}
} // namespace sdrx::radio
