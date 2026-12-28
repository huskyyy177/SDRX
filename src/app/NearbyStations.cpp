#include "app/NearbyStations.h"
#include "app/UiText.h"
#include "core/Types.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>
#include <QTimer>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace sdrx {
namespace {
constexpr qsizetype maxBody = 32 * 1024 * 1024;
constexpr int maxMarkers = 2000;
struct Candidate { double hz, km; QString name; double lat,lon; };
struct Selection { double lat, lon; int radius; };

bool validCoordinates(double lat, double lon) {
    return std::abs(lat) <= 90 && std::abs(lon) <= 180;
}
double distance(const Selection& site, double lat, double lon) {
    constexpr double rad = kPi / 180;
    const double a = std::sin((lat - site.lat) * rad / 2), b = std::sin((lon - site.lon) * rad / 2);
    const double h = a*a + std::cos(site.lat*rad) * std::cos(lat*rad) * b*b;
    return 12742 * std::asin(std::sqrt(std::clamp(h, 0., 1.)));
}

// Resolve the named columns once. Only materialize fields requested by the caller.
// Quoted airport names and escaped quotes or line feeds in the source are legal CSV.
template<class Visit>
bool readColumns(const QByteArray& csv, const QList<QByteArray>& names, Visit visit) {
    if (csv.isEmpty() || csv.size() > maxBody || csv.contains('\0')) return false;
    QList<QByteArray> header, fields(names.size());
    QList<int> columns;
    QByteArray value;
    bool quoted = false, closed = false, start = true, gotRow = false;
    int column = 0;
    for (qsizetype i = csv.startsWith("\xef\xbb\xbf") ? 3 : 0; i <= csv.size(); ++i) {
        const bool end = i == csv.size();
        const char ch = end ? '\n' : csv[i];
        const int field = columns.value(column, -1);
        const bool keep = columns.isEmpty() || field >= 0;
        if (quoted) {
            if (end) return false;
            if (ch == '"') {
                if (i+1 < csv.size() && csv[i+1] == '"') { if (keep) value += ch; ++i; }
                else { quoted = false; closed = true; }
            } else if (keep) value += ch;
        } else if (ch == ',' || ch == '\n' || ch == '\r') {
            if (ch == '\r' && i+1 < csv.size() && csv[i+1] == '\n') ++i;
            if (column == 0 && start && ch != ',') continue;
            if (columns.isEmpty()) header.append(value);
            else if (field >= 0) fields[field] = value;
            value.clear(); closed = false; start = true;
            if (++column > 128) return false;
            if (ch == ',') continue;
            if (columns.isEmpty()) {
                columns.fill(-1, header.size());
                for (int n = 0; n < names.size(); ++n) {
                    const auto index = header.indexOf(names[n]);
                    if (index < 0) return false;
                    columns[index] = n;
                }
            } else {
                if (column != columns.size()) return false;
                visit(fields); gotRow = true;
            }
            column = 0;
        } else if (ch == '"' && start) { quoted = true; start = false; }
        else {
            if (closed || ch == '"') return false;
            start = false;
            if (keep) value += ch;
        }
    }
    return gotRow;
}

bool airports(const QList<QByteArray>& csv, const Selection& site, QList<Candidate>& results) {
    QHash<QByteArray, Candidate> local;
    const bool validSites = readColumns(csv[0], {"ident", "latitude_deg", "longitude_deg", "type"}, [&](const auto& row) {
        bool latOk, lonOk;
        const double lat = row[1].toDouble(&latOk), lon = row[2].toDouble(&lonOk);
        if (!latOk || !lonOk || !validCoordinates(lat, lon) || row[3] == "closed" || row[0].isEmpty()) return;
        const double km = distance(site, lat, lon);
        if (km <= site.radius) local.insert(row[0], {0,km,{},lat,lon});
    });
    if (!validSites) return false;
    return readColumns(csv[1], {"airport_ident", "type", "frequency_mhz"}, [&](const auto& row) {
        const auto found = local.constFind(row[0]);
        const double hz = std::round(row[2].toDouble() * 1e6);
        if (found != local.cend() && validReceiveFrequency(hz) && !row[1].isEmpty())
            results.append({hz, found->km, QString::fromUtf8(row[0] + ' ' + row[1]).left(100),found->lat,found->lon});
    });
}

bool repeaters(const QByteArray& json, const Selection& site, QList<Candidate>& results) {
    const auto directory = QJsonDocument::fromJson(json).array();
    int known = 0;
    for (const auto item : directory) {
        const auto row = item.toObject();
        const double invalid = std::numeric_limits<double>::quiet_NaN();
        const double lat = row["latitude"].toDouble(invalid), lon = row["longitude"].toDouble(invalid);
        const double hz = row["frequency"].toDouble(); // hearham publishes repeater outputs in Hz
        const QString call = row["callsign"].toString().simplified().left(32);
        if (!validCoordinates(lat, lon) || !validReceiveFrequency(hz) || call.isEmpty()) continue;
        ++known;
        if (row["operational"].toInt() != 1) continue;
        const double km = distance(site, lat, lon);
        if (km <= site.radius) results.append({hz, km, (call + ' ' + row["mode"].toString().left(24)).trimmed(),lat,lon});
    }
    return known > 0;
}

bool writeFile(const QString& path, const QByteArray& data) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}
}

struct NearbyStations::Request {
    Selection site;
    QString provider;
    QStringList files;
    QList<QByteArray> bodies;
    bool downloaded = false;
    QString error;
    int remaining = 0;
    qint64 receivedBytes = 0;
    int reportedMiB = -1;
};

NearbyStations::NearbyStations(const QString& directory, QObject* parent) : QObject(parent), directory_(directory) {
    QFile file(QDir(directory).filePath("nearby-markers.json"));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 2*1024*1024) return;
    const auto saved = QJsonDocument::fromJson(file.readAll()).object();
    const auto markers = saved["markers"].toArray();
    if (saved["version"].toInt() != 1 || markers.size() > 2*maxMarkers) return;
    view_ = saved["view"].toObject().toVariantMap();
    markers_ = markers.toVariantList();
}
QVariantList NearbyStations::geoMarkers() const {
    QVariantList result;
    for(const auto& value:markers_) {
        auto m=value.toMap();
        if(!m.contains("lat") || !m.contains("lon")) continue;
        auto provider=m["provider"].toString();
        m["source"]=provider;
        m["id"]=m["name"];m["hz"]=m["start"];
        m["uid"]=provider+"/"+m["name"].toString()+"/"+m["hz"].toString();
        m["kind"]=provider=="OurAirports"?"airport":"station";
        if(provider=="OurAirports") m["mode"]="AM";
        result<<m;
    }
    return result;
}
QVariantList NearbyStations::labels(double low, double high) const {
    QVariantList labels;
    for (const auto& value : markers_) {
        const auto row = value.toMap();
        const double hz = row["start"].toDouble();
        if (hz >= low && hz <= high) labels << value;
        if (labels.size() >= 256) break;
    }
    std::sort(labels.begin(), labels.end(), [](const QVariant& a, const QVariant& b){return a.toMap()["start"].toDouble() < b.toMap()["start"].toDouble();});
    return labels;
}
void NearbyStations::clear() {
    if (busy_) return;
    QFile snapshot(QDir(directory_).filePath("nearby-markers.json"));
    if (snapshot.exists() && !snapshot.remove()) { fail(snapshot.errorString()); return; }
    markers_.clear(); view_.clear(); status_.clear(); emit labelsChanged(); emit changed();
}
void NearbyStations::cancelDownload() {
    if (!network_) return;
    // Abort through the replies so the ordinary completion path releases the manager.
    const auto replies = network_->findChildren<QNetworkReply*>();
    for (auto* reply : replies) if (reply->isRunning()) reply->abort();
}
void NearbyStations::fail(const QString& error) {
    busy_ = false; status_ = error; emit changed();
}
void NearbyStations::select(const QString& provider, double lat, double lon, int radius, bool refresh) {
    if (busy_) return;
    if ((provider != "OurAirports" && provider != "Hearham") || !validCoordinates(lat, lon) || radius < 1 || radius > 300) {
        fail(uiText("请输入有效经纬度和 1–300 km 半径")); return;
    }
    auto req = std::make_shared<Request>();
    req->site = {lat, lon, radius}; req->provider = provider;
    const bool air = provider == "OurAirports";
    const QStringList urls = air ? QStringList{"https://davidmegginson.github.io/ourairports-data/airports.csv", "https://davidmegginson.github.io/ourairports-data/airport-frequencies.csv"}
                                 : QStringList{"https://hearham.com/api/repeaters/v1"};
    req->files = air ? QStringList{"nearby-airports.csv", "nearby-airport-frequencies.csv"} : QStringList{"nearby-repeaters.json"};
    req->bodies.resize(urls.size());
    bool cached = !refresh;
    for (int i = 0; cached && i < urls.size(); ++i) {
        QFile file(QDir(directory_).filePath(req->files[i]));
        cached = file.open(QIODevice::ReadOnly) && file.size() > 0 && file.size() <= maxBody;
        if (cached) req->bodies[i] = file.readAll();
    }
    busy_ = true; status_ = cached ? uiText("正在筛选本地目录") : uiText("正在下载台站目录"); emit changed();
    if (cached) { finish(req); return; }
    auto manager = new QNetworkAccessManager(this);
    network_ = manager;
    req->remaining = int(urls.size()); req->downloaded = true;
    for (int i = 0; i < urls.size(); ++i) {
        req->bodies[i].clear();
        QNetworkRequest request{QUrl(urls[i])};
        request.setTransferTimeout(30000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
        auto reply = manager->get(request);
        reply->setReadBufferSize(256*1024);
        QTimer::singleShot(8 * 60 * 1000, reply, [reply] { if (reply->isRunning()) reply->abort(); });
        auto collect = [this, req, reply, i] {
            const auto chunk = reply->readAll();
            if (chunk.size() > maxBody - req->bodies[i].size()) { req->error = uiText("台站目录超过大小限制"); reply->abort(); }
            else {
                req->bodies[i].append(chunk);
                req->receivedBytes += chunk.size();
                const auto mib = int(req->receivedBytes >> 20);
                if (mib != req->reportedMiB) {
                    req->reportedMiB = mib;
                    status_ = uiText("正在下载台站目录") + QString(" · %1 MiB").arg(mib);
                    emit changed();
                }
            }
        };
        connect(reply, &QIODevice::readyRead, this, collect);
        connect(reply, &QNetworkReply::finished, this, [this, req, manager, reply, collect] {
            if (reply->error() == QNetworkReply::NoError && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) collect();
            else if (req->error.isEmpty()) req->error = reply->errorString();
            if (--req->remaining) return;
            network_.clear(); manager->deleteLater();
            if (!req->error.isEmpty()) fail(req->error); else finish(req);
        });
    }
}
void NearbyStations::finish(const std::shared_ptr<Request>& req) {
    using Result = std::pair<bool, QVariantList>;
    auto watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, req, watcher] {
        const auto [ok, markers] = watcher->result(); watcher->deleteLater();
        if (!ok) { fail(uiText("目录格式无效，请更新目录")); return; }
        const QDir dir(directory_);
        QVariantList visible = markers;
        if (view_.value("lat").toDouble() == req->site.lat && view_.value("lon").toDouble() == req->site.lon && view_.value("km").toInt() == req->site.radius) {
            for (const auto& value : markers_) {
                if (value.toMap()["provider"].toString() != req->provider) visible.append(value);
            }
        }
        std::stable_sort(visible.begin(), visible.end(), [](const QVariant& a, const QVariant& b) {return a.toMap()["km"].toDouble() < b.toMap()["km"].toDouble();});
        const QVariantMap view{{"provider", req->provider}, {"lat", req->site.lat}, {"lon", req->site.lon},
            {"km", req->site.radius}, {"count", visible.size()}};
        const QJsonObject snapshot{{"version", 1}, {"view", QJsonObject::fromVariantMap(view)}, {"markers", QJsonArray::fromVariantList(visible)}};
        if (!dir.mkpath(".") || !writeFile(dir.filePath("nearby-markers.json"), QJsonDocument(snapshot).toJson(QJsonDocument::Compact))) {
            fail(uiText("无法保存附近台站")); return;
        }
        markers_ = visible; view_ = view; status_.clear(); busy_ = false;
        if (req->downloaded) {
            for (int i = 0; i < req->files.size(); ++i)
                if (!writeFile(dir.filePath(req->files[i]), req->bodies[i])) status_ = uiText("台标已保存，原始目录无法缓存");
        }
        emit labelsChanged(); emit changed();
    });
    watcher->setFuture(QtConcurrent::run([req]() -> Result {
        QList<Candidate> matches;
        const bool valid = req->provider == "OurAirports" ? airports(req->bodies, req->site, matches) : repeaters(req->bodies[0], req->site, matches);
        if (!valid) return {false, {}};
        std::stable_sort(matches.begin(), matches.end(), [](const Candidate& a, const Candidate& b) { return a.km < b.km; });
        std::set<std::pair<double, QString>> seen;
        QVariantList rows;
        for (const auto& match : matches) {
            if (!seen.emplace(match.hz, match.name).second) continue;
            rows << QVariantMap{{"name", match.name}, {"start", match.hz}, {"end", match.hz}, {"marker", true}, {"index", -1},
                                {"provider", req->provider}, {"km", match.km},{"lat",match.lat},{"lon",match.lon}};
            if (rows.size() == maxMarkers) break;
        }
        return {true, rows};
    }));
}
}
