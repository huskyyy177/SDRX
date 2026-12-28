// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dsp/SpectrumEvents.h"
#include <QFutureWatcher>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <atomic>
#include <limits>
#include <mutex>

namespace sdrx {

// Lifetime is tied to one receiver. FFT work never opens the database, and
// database reads/writes leave the event loop through a single serial job.
class SpectrumMonitor final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)
    Q_PROPERTY(QVariantMap stats READ stats NOTIFY changed)
    Q_PROPERTY(QVariantList activeEvents READ activeEvents NOTIFY changed)
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(int page READ page NOTIFY changed)
    Q_PROPERTY(bool more READ more NOTIFY changed)
public:
    SpectrumMonitor(const QString& directory,QObject* parent);
    ~SpectrumMonitor() override;
    void observe(const SpectrumFrame& frame);
    bool enabled() const {return enabled_.load(std::memory_order_relaxed);}
    QString session() const {return session_;}
    bool busy() const {return pending_;}
    int page() const {return int(previous_.size())+1;}
    bool more() const {return more_;}
    QVariantList activeEvents() const {return live_;}
    QVariantList history() const {return history_;}
    QVariantMap stats() const {return stats_;}
    QString error() const {return error_;}
    Q_INVOKABLE bool start(int training,int guard,int exponent,int minHits,int holdMs);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void search(double centerHz,double spanHz,int hours);
    Q_INVOKABLE bool searchUtc(double centerHz,double spanHz,const QString& from,const QString& until);
    Q_INVOKABLE void navigate(bool older);
    Q_INVOKABLE bool exportCsv(const QUrl& path) const;
    Q_INVOKABLE QVariantMap observation(const QString& eventKey) const;
signals:
    void changed();
    void historyChanged();
private:
    struct Record { QString session; SpectrumEvent event; };
    struct Cursor {
        qint64 time=std::numeric_limits<qint64>::max();
        qint64 row=std::numeric_limits<qint64>::max();
    };
    struct Filter {
        double center=0,span=0;
        qint64 first=0,until=std::numeric_limits<qint64>::max();
        Cursor cursor;
    };
    struct Result { QString error; QVariantList history; bool more=false; };
    static Result store(const QString& file,const std::vector<Record>& items,const Filter& filter);
    void select(Filter filter);
    void tick();
    void schedule();
    void complete();
    void collect();
    QString file_,session_,error_;
    QTimer timer_;
    std::mutex mutex_;
    std::unique_ptr<SpectrumEvents> tracker_;
    std::atomic_bool enabled_{false};
    std::atomic<std::uint64_t> missed_{0};
    std::uint64_t overflow_=0;
    std::vector<Record> backlog_;
    QFutureWatcher<Result> writer_;
    bool pending_=false, refresh_=false;
    std::size_t inflight_=0;
    Filter filter_;
    std::vector<Cursor> previous_;
    bool more_=false;
    int ticks_=0;
    QVariantList live_,history_;
    QVariantMap stats_;
};
} // namespace sdrx
