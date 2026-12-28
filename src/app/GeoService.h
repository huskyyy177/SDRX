#pragma once
#include "geo/GeoArchive.h"
#include <QObject>
#include <memory>
#include <QTimer>
#include <QThreadPool>
#include <QUrl>
#include <QNetworkAccessManager>
#include <QFutureWatcher>
#include <QMap>
#include <QSettings>
#include <QVariantMap>

namespace sdrx {
class AppController;
namespace radio {class NativeChannel;}
class GeoService final:public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap station READ station NOTIFY stationChanged)
    Q_PROPERTY(QVariantMap task READ task NOTIFY jobsChanged)
    Q_PROPERTY(QVariantList catalog READ catalog NOTIFY catalogChanged)
    Q_PROPERTY(QVariantList queue READ queue NOTIFY jobsChanged)
    Q_PROPERTY(QVariantMap prediction READ prediction NOTIFY predictionChanged)
    Q_PROPERTY(bool computing READ computing NOTIFY predictionChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString archiveError READ archiveError NOTIFY eventsChanged)
    Q_PROPERTY(bool updating READ updating NOTIFY catalogChanged)
    Q_PROPERTY(QString feed READ feed NOTIFY catalogChanged)
    Q_PROPERTY(QVariantList history READ history NOTIFY eventsChanged)
    Q_PROPERTY(qint64 replayUtc READ replayUtc NOTIFY eventsChanged)
    Q_PROPERTY(bool automated READ automated NOTIFY jobsChanged)
    Q_PROPERTY(QVariantList reports READ reports NOTIFY reportsChanged)
    Q_PROPERTY(int finalizing READ finalizing NOTIFY jobsChanged)
    Q_PROPERTY(QVariantMap survey READ survey NOTIFY surveyChanged)
    Q_PROPERTY(QVariantList discoveries READ discoveries NOTIFY surveyChanged)
    Q_PROPERTY(QVariantMap analysis READ analysis NOTIFY analysisChanged)
public:
    GeoService(AppController&,const QString& directory);
    ~GeoService() override;
    QVariantMap station() const {return settings_.value("station").toMap();}
    QVariantMap task() const {return active_;}
    Q_INVOKABLE void remember(double lat,double lon,QString elements,double hz,QString mode);
    Q_INVOKABLE void stopRotor();
    void collect();
    QVariantList catalog() const {return catalog_;}
    QVariantList queue() const {return jobs_;}
    QVariantMap prediction() const {return prediction_;}
    bool computing() const {return forecast_.isRunning();}
    bool updating() const {return updating_;}
    bool automated() const {return !active_.isEmpty();}
    QVariantMap survey() const;
    QVariantList discoveries() const {return discoveries_;}
    QVariantMap analysis() const {return analysis_;}
    QVariantList reports() const {return reports_;}
    int finalizing() const {return finalizing_;}
    Q_INVOKABLE QVariantList searchReports(QString term,int offset);
    Q_INVOKABLE QVariantList missionEvents(const QString& id,int limit,int offset);
    Q_INVOKABLE bool openReport(const QString& id);
    Q_INVOKABLE QVariantMap report(const QString& id);
    Q_INVOKABLE bool replay(const QString& id,int segment=0);
    Q_INVOKABLE bool startSurvey(double minSnr,int seconds,int cooldown,int limit,bool capture);
    Q_INVOKABLE void stopSurvey();
    Q_INVOKABLE bool analyze(double hz,double width);
    Q_INVOKABLE bool plan(const QVariantMap& target,qint64 start,int seconds,QString mode,
                          QString decoder,bool audio,double width=0);
    Q_INVOKABLE bool cancelMission(const QString& id);
    bool reserved(qint64 first,qint64 last) const;
    bool conflictsDaily(int minute,int seconds,int days) const;
    void receiverClosing();
    QString feed() const {return settings_.value("feed").toString();}
    QString status() const {return status_;}
    QString archiveError() const;
    QVariantList history() const {return history_;}
    qint64 replayUtc() const {return replayUtc_;}
    Q_INVOKABLE void importCatalog(const QUrl& url);
    Q_INVOKABLE void updateCatalog(const QString& group,bool automatic);
    Q_INVOKABLE QString predict(QString tle,double lat,double lon,double hz,int days);
    Q_INVOKABLE bool schedule(int index,QString mode,QString decoder,bool audio,bool rotor,QString forecastId={});
    Q_INVOKABLE void cancel(int index);
    Q_INVOKABLE bool tune(double hz,QString mode);
    Q_INVOKABLE QVariantList query(QString text,qint64 from,qint64 to);
    Q_INVOKABLE void exportRows(QUrl url,QString format,QVariantList rows);
    Q_INVOKABLE QVariantList snapshot(qint64 utc);
    Q_INVOKABLE QVariantList missionSnapshot(const QString& id,qint64 utc);
    Q_INVOKABLE QVariantList coverage(double lat,double lon,double km);
    Q_INVOKABLE QVariantMap link(double lat,double lon,double destLat,double destLon,double hz,double txHeight,double rxHeight,double layerKm,double criticalMHz,QString profile);
    Q_INVOKABLE void measure(double lat,double lon);
    Q_INVOKABLE QVariantList loadLayer(QUrl path);
signals:
    void stationChanged();
    void surveyChanged();
    void analysisChanged();
    void reportsChanged();
    void aptReady(QUrl image,QString orbit,QString firstUtc);
    void catalogChanged();
    void predictionChanged();
    void jobsChanged();
    void eventsChanged();
    void statusChanged();
private:
    void message(const QString& msg);
    void ingest(const QByteArray& data);
    void tick();
    void armWindow();
    void finish(const QString& reason);
    void saveJobs();
    bool enqueue(QVariantMap job);
    bool acquire(qint64 t);
    bool prepare(qint64 t);
    bool record(qint64 t);
    bool mount(QString decoder);
    void surveyTick();
    void surveyFinished();
    void resetSurveyHistory();
    void updateDiscovery(const QVariantList& rows);
    void saveReport(QVariantMap job);
    struct TrackSegment {QString path;qint64 start,end;};
    QList<TrackSegment> recentTracks_;
    void saveTrack(const TrackSegment& part,const QString& mission);
    void markMissionEvent(QVariantMap& row,bool snapshot);
    void archiveSnapshot(QVariantList rows);
    void checkpoint();
    void restoreJobs();
    QFutureWatcher<QVariantMap> surveyWorker_;
    QVariantMap surveyOptions_,analysis_,manual_,inFlight_;
    QVariantList discoveries_,reports_;
    QList<QPair<double,qint64>> cooldowns_;
    qint64 nextSurvey_=0;
    quint64 surveyGeneration_=0;
    std::uint64_t surveyCursor_=0,missionCursor_=0,lastObservationCursor_=0,surveyRf_=0;
    int surveyOffset_=0;
    int finalizing_=0;
    QString cfarSession_;
    bool closing_=false;
    std::shared_ptr<radio::NativeChannel> mounted_;
    AppController& app_;
    QSettings settings_;
    geo::Archive archive_;
    geo::TrackReader track_;
    QThreadPool writer_;
    QMap<QString,QString> trackErrors_; // Accessed only by the serial archive writer.
    QNetworkAccessManager net_;
    QTimer timer_,refresh_,window_;
    QFutureWatcher<QVariantMap> forecast_;
    QString status_;
    QVariantList catalog_,jobs_,history_;
    QVariantMap prediction_,active_,params_;
    QString playbackPath_;
    qint64 replayUtc_=0,firstUtc_=0,playbackMs_=-1;
    std::uint64_t missed_=0,generation_=0;
    bool updating_=false;
};
}
