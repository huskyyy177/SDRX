#pragma once
#include <QSqlDatabase>
#include <QVariantList>
#include <QFile>
namespace sdrx::geo {
// Streaming reader. Cache only the most recent 15 minutes of fixes.
class TrackReader {
public:
    bool select(QString iqPath);
    QVariantList at(qint64 utc,qint64 first);
private:
    QFile file_;
    QVariantList points_;
    qint64 cursor_=0,next_=0;
};
class Archive {
public:
    explicit Archive(const QString& path);
    ~Archive();
    Q_DISABLE_COPY(Archive)
    bool append(const QVariantList& rows);
    bool indexMission(const QVariantMap& report);
    QVariantMap mission(const QString& id);
    QVariantList recentMissions(int limit=100,int offset=0,const QString& term={});
    QVariantList missionEvents(const QString& id,int limit,int offset=0);
    QVariantList missionTargets(const QString& id,qint64 utc);
    void exportMission(const QString& base,QVariantMap& report);
    QVariantList search(QString text,qint64 from,qint64 to,int limit=500,const QString& stream={});
    QVariantList targets(qint64 utc,const QString& stream={},qint64 earliest=0);
    QVariantList fileTargets(const QString& path,qint64 ms);
    QString saveTrack(QString iqPath,qint64 from,qint64 end,QString mission={});
    static QVariantList reconstruct(const QVariantList& rows);
    static QString write(const QString& path,const QString& format,const QVariantList& rows);
    QString error;
private:
    QSqlDatabase db_;
};
}
