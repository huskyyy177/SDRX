// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SpectrumMonitor.h"
#include "app/UiText.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTextStream>
#include <QUuid>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace sdrx {
namespace {
QVariantMap eventRow(const SpectrumEvent& e,const QString& session) {
    return {{"utc",QDateTime::fromMSecsSinceEpoch(e.utcMs,Qt::UTC).toString("yyyy-MM-dd HH:mm:ss.zzz")},
        {"frequency",e.peakHz},{"peak",e.peakDb},{"snr",e.snrDb},{"width",e.widthHz},{"duration",e.seconds()},
        {"observed",e.observed/e.rate},{"hits",qulonglong(e.hits)},{"ended",e.ended},{"bin",e.binHz},
        {"center",e.centerHz},{"rate",e.rate},{"eventId",qulonglong(e.id)},{"timeMs",qlonglong(e.utcMs)},
        {"eventKey",session+"/"+QString::number(e.id)}};
}
}
SpectrumMonitor::SpectrumMonitor(const QString& dir,QObject* parent):QObject(parent),
    file_(QDir(dir).filePath("spectrum-events.sqlite")) {
    timer_.setInterval(400);
    connect(&timer_,&QTimer::timeout,this,&SpectrumMonitor::tick);
    connect(&writer_,&QFutureWatcher<Result>::finished,this,&SpectrumMonitor::complete);
}
SpectrumMonitor::~SpectrumMonitor() {
    disconnect(&writer_,nullptr,this,nullptr);
    stop();
    if (pending_) {
        writer_.waitForFinished();
        if (writer_.result().error.isEmpty()) backlog_.erase(backlog_.begin(),backlog_.begin()+inflight_);
    }
    if (!backlog_.empty()) store(file_,backlog_,filter_);
}
void SpectrumMonitor::observe(const SpectrumFrame& f) {
    if (!enabled()) return;
    std::unique_lock lock(mutex_,std::try_to_lock);
    if (!lock) {++missed_;return;}
    if (tracker_ && enabled()) tracker_->observe(f,QDateTime::currentMSecsSinceEpoch());
}
bool SpectrumMonitor::start(int training,int guard,int exponent,int minHits,int holdMs) {
    const CfarSettings s{unsigned(training),unsigned(guard),unsigned(minHits),std::pow(10.,-double(exponent)),holdMs*.001};
    if (!s.valid() || enabled()) return false;
    {
        std::lock_guard lock(mutex_);
        tracker_=std::make_unique<SpectrumEvents>(s);
        session_=QUuid::createUuid().toString(QUuid::WithoutBraces);
        missed_=0;
        overflow_=0;
        enabled_=true;
    }
    ticks_=0;
    error_.clear();
    timer_.start();
    refresh_=true;
    tick();
    return true;
}
void SpectrumMonitor::stop() {
    if (!enabled_.exchange(false)) return;
    timer_.stop();
    {std::lock_guard lock(mutex_);tracker_->finish();}
    tick();
}
void SpectrumMonitor::collect() {
    if (!tracker_) return;
    std::vector<SpectrumEvent> done,live;
    std::uint64_t windows=0,dropped=0,excluded=0;
    {
        std::lock_guard lock(mutex_);
        done=tracker_->drain();
        live=tracker_->live();
        windows=tracker_->windows;dropped=tracker_->dropped;excluded=tracker_->excluded;
    }
    live_.clear();
    auto append=[&](const SpectrumEvent& e) {
        if (backlog_.size()<8192) backlog_.push_back({session_,e});
        else {error_=uiText("事件写入积压，部分记录未保存");++overflow_;}
    };
    for (auto& e:done) append(e);
    // Checkpoint ongoing events every ten seconds. A later update replaces
    // this row by (session,id), including the final observation on stop.
    const bool checkpoint=(++ticks_%25)==0;
    for (auto& e:live) if (e.hits>=tracker_->settings.minHits) {
        live_.append(eventRow(e,session_));
        if (checkpoint) append(e);
    }
    stats_={{"windows",qulonglong(windows)},{"dropped",qulonglong(dropped+overflow_)},
        {"excluded",qulonglong(excluded+missed_.load())},{"pending",qulonglong(backlog_.size())}};
}
QVariantMap SpectrumMonitor::observation(const QString& eventKey) const {
    // Resolve stable session/event IDs. An index could refer to another
    // emitter after the live list changes or a history page is fetched.
    if (eventKey.isEmpty()) return {};
    for (const auto* items:{&live_,&history_}) for (const auto& item:*items) {
        const auto event=item.toMap();
        if (event["eventKey"]!=eventKey) continue;
        const auto hz=event["frequency"].toDouble();
        return {{"id",QString("CFAR · %1 Hz").arg(hz,0,'f',0)},{"targetId",eventKey},
                {"time",event["timeMs"]},{"kind","cfar"},{"hz",hz},{"mode","RAW"},
                {"width",std::clamp(1.45*event["width"].toDouble(),3000.,8e7)},{"spectrumEvent",event}};
    }
    return {};
}
void SpectrumMonitor::tick() {
    collect();
    schedule();
    emit changed();
}
void SpectrumMonitor::search(double hz,double span,int hours) {
    if (!(hz>=0 && hz<=1e10 && span>=0 && span<=2e10) || hours<0 || hours>87600) return;
    select({hz,span,hours ? QDateTime::currentMSecsSinceEpoch()-3600000LL*hours : 0LL});
}
bool SpectrumMonitor::searchUtc(double hz,double span,const QString& from,const QString& until) {
    if (!(hz>=0 && hz<=1e10 && span>=0 && span<=2e10)) return false;
    auto parse=[](QString input,qint64& value) {
        input=input.trimmed();
        if (input.isEmpty()) return true;
        input.replace(' ','T');
        if (input.size()==10) input+="T00:00:00";
        if (input.size()!=19) return false;
        const auto t=QDateTime::fromString(input+"Z",Qt::ISODate);
        if (!t.isValid()) return false;
        value=t.toMSecsSinceEpoch();
        return value>=0;
    };
    Filter filter{hz,span};
    if (!parse(from,filter.first) || !parse(until,filter.until) || filter.first>=filter.until) return false;
    select(filter);
    return true;
}
void SpectrumMonitor::select(Filter filter) {
    filter_=filter;
    previous_.clear();
    history_.clear();
    emit historyChanged();
    more_=false;
    refresh_=true;
    schedule();
    emit changed();
}
void SpectrumMonitor::navigate(bool older) {
    if (pending_) return;
    if (older) {
        if (!more_ || history_.isEmpty()) return;
        const auto last=history_.last().toMap();
        previous_.push_back(filter_.cursor);
        filter_.cursor={last["timeMs"].toLongLong(),last["row"].toLongLong()};
    } else {
        if (previous_.empty()) return;
        filter_.cursor=previous_.back();
        previous_.pop_back();
    }
    history_.clear();
    emit historyChanged();
    more_=false;
    refresh_=true;
    schedule();
    emit changed();
}
void SpectrumMonitor::schedule() {
    if (pending_ || (backlog_.empty() && !refresh_) || (!error_.isEmpty() && !refresh_)) return;
    pending_=true;refresh_=false;
    inflight_=backlog_.size();
    writer_.setFuture(QtConcurrent::run([path=file_,items=backlog_,filter=filter_] {
        return store(path,items,filter);
    }));
}
void SpectrumMonitor::complete() {
    if (!pending_) return;
    const auto result=writer_.result();
    pending_=false;
    error_=result.error;
    if (error_.isEmpty()) {
        backlog_.erase(backlog_.begin(),backlog_.begin()+inflight_);
        stats_["pending"]=qulonglong(backlog_.size());
        if (!refresh_) {
            more_=result.more;
            if (history_!=result.history) {history_=result.history;emit historyChanged();}
        }
    }
    schedule();
    emit changed();
}

SpectrumMonitor::Result SpectrumMonitor::store(const QString& path,const std::vector<Record>& items,const Filter& f) {
    const auto id=QUuid::createUuid().toString();
    auto run=[&]() -> Result {
        auto db=QSqlDatabase::addDatabase("QSQLITE",id);
        db.setDatabaseName(path);
        db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=1500");
        if (!db.open()) return {db.lastError().text(),{}};
        QSqlQuery q(db);
        if (!q.exec("CREATE TABLE IF NOT EXISTS events (session TEXT, id INTEGER, utc_ms INTEGER, hz REAL, "
                    "peak REAL, snr REAL, width REAL, duration REAL, observed REAL, hits INTEGER, ended INTEGER, "
                    "bin REAL, center REAL, rate REAL, PRIMARY KEY(session,id))") ||
            !q.exec("CREATE INDEX IF NOT EXISTS event_time ON events(utc_ms DESC)") ||
            !q.exec("CREATE INDEX IF NOT EXISTS event_freq ON events(hz,utc_ms DESC)")) return {q.lastError().text(),{}};
        if (!items.empty()) {
            if (!db.transaction()) return {db.lastError().text(),{}};
            // Preserve rowid across periodic snapshots. Together with the
            // first-detection time this gives a stable cursor for tied events.
            if (!q.prepare("INSERT INTO events VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(session,id) "
                           "DO UPDATE SET hz=excluded.hz,peak=excluded.peak,snr=excluded.snr,width=excluded.width,"
                           "duration=excluded.duration,observed=excluded.observed,hits=excluded.hits,ended=excluded.ended"))
                return {q.lastError().text(),{}};
            for (const auto& r:items) {
                const auto& e=r.event;
                q.bindValue(0,r.session); q.bindValue(1,qlonglong(e.id));q.bindValue(2,qlonglong(e.utcMs));
                q.bindValue(3,e.peakHz); q.bindValue(4,e.peakDb);q.bindValue(5,e.snrDb);q.bindValue(6,e.widthHz);
                q.bindValue(7,e.seconds());q.bindValue(8,e.observed/e.rate);q.bindValue(9,qlonglong(e.hits));
                q.bindValue(10,int(e.ended));q.bindValue(11,e.binHz);q.bindValue(12,e.centerHz);q.bindValue(13,e.rate);
                if (!q.exec()) {db.rollback();return {q.lastError().text(),{}};}
            }
            if (!db.commit()) return {db.lastError().text(),{}};
        }
        if (!q.prepare("SELECT utc_ms,hz,peak,snr,width,duration,observed,hits,ended,bin,rowid,session,id,center,rate FROM events "
                       "WHERE hz BETWEEN ? AND ? AND utc_ms>=? AND utc_ms<? AND (utc_ms,rowid)<(?,?) "
                       "ORDER BY utc_ms DESC,rowid DESC LIMIT 251"))
            return {q.lastError().text(),{}};
        q.addBindValue(f.span>0 ? f.center-f.span/2 : -1.e10);
        q.addBindValue(f.span>0 ? f.center+f.span/2 : 1.e10);
        q.addBindValue(f.first);
        q.addBindValue(f.until);
        q.addBindValue(f.cursor.time);
        q.addBindValue(f.cursor.row);
        if (!q.exec()) return {q.lastError().text(),{}};
        Result result;
        while (q.next()) {
            if (result.history.size()==250) {result.more=true;break;}
            result.history.append(QVariantMap{
                {"timeMs",q.value(0)},{"row",q.value(10)},
                {"eventKey",q.value(11).toString()+"/"+q.value(12).toString()},{"eventId",q.value(12)},
                {"center",q.value(13)},{"rate",q.value(14)},
                {"utc",QDateTime::fromMSecsSinceEpoch(q.value(0).toLongLong(),Qt::UTC).toString("yyyy-MM-dd HH:mm:ss.zzz")},
                {"frequency",q.value(1)},{"peak",q.value(2)},{"snr",q.value(3)},{"width",q.value(4)},
                {"duration",q.value(5)},{"observed",q.value(6)},{"hits",q.value(7)},{"ended",q.value(8).toBool()},
                {"bin",q.value(9)}});
        }
        return result;
    };
    auto result=run();
    QSqlDatabase::removeDatabase(id);
    return result;
}

bool SpectrumMonitor::exportCsv(const QUrl& path) const {
    if (!path.isLocalFile() || history_.isEmpty()) return false;
    QFile file(path.toLocalFile());
    if (!file.open(QIODevice::NewOnly|QIODevice::WriteOnly)) return false;
    QTextStream out(&file);
    out<<"utc,peak_hz,peak_dbfs,snr_db,width_hz,duration_s,observed_s,hits,ended,bin_hz\n";
    for (auto& row:history_) {
        const auto e=row.toMap();
        out<<e["utc"].toString();
        for (auto key:{"frequency","peak","snr","width","duration","observed","hits","ended","bin"})
            out<<','<<e.value(key).toString();
        out<<'\n';
    }
    out.flush();
    if (out.status()==QTextStream::Ok && file.flush()) return true;
    file.remove();
    return false;
}
} // namespace sdrx
