// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SmokeTest.h"
#include "app/ReceiverWindows.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QCoreApplication>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

namespace sdrx {
namespace {
quint64 privateBytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX c{};
    c.cb=sizeof(c);
    if (GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c),sizeof(c)))
        return c.PrivateUsage;
#endif
    return 0;
}
struct Bench {
    std::vector<QPointer<AppController>> receivers;
    QElapsedTimer elapsed;
    quint64 peak=0;
    int count=0,n=0;
    bool stress=false,requested=false,hit=true;
    double maxMs=0;
    qint64 lastNs=0,lastUi=0;
};
}
void scheduleReceiverBench(AppController& primary,ReceiverWindows& windows,const QString& directory) {
    QTimer::singleShot(150,&primary,[&primary,&windows,directory] {
        auto st=std::make_shared<Bench>();
        st->count=qEnvironmentVariableIntValue("SDRX_BENCH_VFOS");
        st->n=qEnvironmentVariableIntValue("SDRX_BENCH_FFT");
        const int count=qEnvironmentVariableIntValue("SDRX_BENCH_WINDOWS");
        const auto iq=QUrl::fromLocalFile(qEnvironmentVariable("SDRX_BENCH_INPUT"));
        st->stress=st->n==kMaxFftSize;
        if (count<1 || count>4 || st->count<1 || st->count>kMaxVfos || st->n<1024 || st->n>kMaxFftSize)
            {QCoreApplication::exit(3);return;}
        for (int i=0;i<count;++i) {
            auto* c=i ? windows.createTestWindow() : &primary;
            if (!c) {QCoreApplication::exit(4);return;}
            st->receivers.emplace_back(c);
            c->stop();c->setMuted(true);
            c->setSetting("display.gpu_fft",bool(qEnvironmentVariableIntValue("SDRX_BENCH_GPU")));
            c->setFftSize(st->n);
            if (!c->loadRawFile(iq,2048000,100e6,"ci16_le")) {QCoreApplication::exit(5);return;}
            for (int id=0;id<st->count;++id) {
                if (id && c->addVfo()!=id) {QCoreApplication::exit(6);return;}
                c->setActiveMode(c->demodModes().indexOf("NFM"));
                c->setActiveBandwidth(12500);
                c->setActiveFrequency(100025000);
            }
            c->setActiveVfo(0);
            if (st->stress) {
                const auto bands=QUrl::fromLocalFile(QDir(directory).absoluteFilePath("bands.json"));
                if (!c->importBandPlan(bands) || c->bandPlan().size()!=10000) {QCoreApplication::exit(7);return;}
                c->enableReplay(true);
            }
        }
        // Let queued configuration changes land before starting identical files.
        QTimer::singleShot(250,&primary,[st,directory,&primary] {
            for (auto c:st->receivers) if (c) c->start();
            auto* tick=new QTimer(&primary);
            tick->setTimerType(Qt::PreciseTimer);
            st->elapsed.start();
            QObject::connect(tick,&QTimer::timeout,&primary,[st,directory,tick,&primary] {
                const auto elapsedNs=st->elapsed.nsecsElapsed(),ms=elapsedNs/1000000;
                st->peak=std::max(st->peak,privateBytes());
                if (st->lastNs) st->maxMs=std::max(st->maxMs,(elapsedNs-st->lastNs)*1e-6);
                st->lastNs=elapsedNs;
                if (st->stress && ms-st->lastUi>=80) {
                    st->lastUi=ms;
                    const int vfo=(ms/80)%st->count;
                    primary.setActiveVfo(vfo);
                    primary.setZoom(1.+(ms/80)%64);
                    if (primary.activeVfo()!=vfo || std::abs(primary.activeFrequency()-100025000)>.5)
                        st->hit=false;
                    auto labels=primary.visibleBandLabels(100024950,100025050,12);
                    if (labels.empty() || labels.size()>12) st->hit=false;
                    if (ms>2600 && !st->requested) st->requested=primary.saveReplay();
                }
                if (ms<(st->stress ? 5300:2500)) return;
                tick->stop();
                QJsonArray results;
                bool ok=st->hit;
                for (auto c:st->receivers) {
                    if (!c) {QCoreApplication::exit(8);return;}
                    const auto& s=c->receiverStats();
                    int live=0;
                    for (auto& ch:s.channels) live+=ch.receiving;
                    ok&=s.running && s.presentation.samples>0 && s.source.sampleRate==2048000 &&
                        live==st->count && s.fftResources.peak<=s.fftResources.budget;
                    results.append(QJsonObject{{"id",qint64(s.receiverId)},{"vfos",live},
                        {"fft_workers",int(s.fftWorkers)},{"budget",int(s.fftResources.budget)},
                        {"peak_workers",int(s.fftResources.peak)},{"gpu",s.gpuFft},
                        {"frames",int(s.presentation.samples)},{"p50_ms",s.presentation.p50Ms},
                        {"p95_ms",s.presentation.p95Ms},{"p99_ms",s.presentation.p99Ms},
                        {"fft_p99_ms",s.fftPublication.p99Ms},{"skipped",qint64(s.skippedFftWindows)},
                        {"fft_drops",qint64(s.spectrumQueueDropped)},{"iq_drops",qint64(s.samplesDropped)},
                        {"audio_running",s.audioRunning},{"underruns",qint64(s.audioUnderruns)},
                        {"mix_drops",qint64(s.mixDroppedFrames)},{"rate",s.source.sampleRate}});
                }
                const bool exported=st->requested && QFile::exists(primary.replayState()["file"].toString());
                if (st->stress) ok&=exported;
                const QJsonObject data{{"windows",int(st->receivers.size())},{"vfos",st->count},{"fft",st->n},
                    {"duration_ms",ms},{"private_peak_mib",st->peak/1048576.},{"max_tick_ms",st->maxMs},
                    {"bands",st->stress?10000:0},{"selection_ok",st->hit},{"exported",exported},
                    {"receivers",results},{"ok",ok}};
                QFile report(QDir(directory).absoluteFilePath("measurement.json"));
                const auto bytes=QJsonDocument(data).toJson();
                ok=report.open(QIODevice::WriteOnly|QIODevice::NewOnly) && report.write(bytes)==bytes.size() && ok;
                QCoreApplication::exit(ok ? 0:9);
            });
            tick->start(5);
        });
    });
}
} // namespace sdrx
