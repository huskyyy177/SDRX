// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/ReceiverBenchmark.h"
#include "core/ReceiverEngine.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSysInfo>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <thread>

namespace sdrx {
namespace {
using Clock=std::chrono::steady_clock;
struct Target {
    SoapySourceSettings settings;
    SpectrumConfig spectrum;
    std::vector<DemodParams> channels;
    std::unique_ptr<ReceiverEngine> engine;
    QString driver,hardware,error;
    double dsp=0,fft=0,maxDsp=0,maxFft=0,maxFill=0;
    unsigned ticks=0;
    void start() {
        auto input=std::make_unique<SoapySource>(settings);
        if (!input->isOpen()) throw std::runtime_error(input->error());
        driver=QString::fromStdString(input->capabilities().driverKey);
        hardware=QString::fromStdString(input->capabilities().hardwareKey);
        const double rate=input->streamSampleRate();
        for (auto& c:channels) {
            if (std::abs(c.offsetHz)+.5*c.bandwidthHz>.5*rate) throw std::runtime_error("VFO outside negotiated passband");
            c.tunedHz=input->info().centerFrequency+c.offsetHz;
        }
        engine=std::make_unique<ReceiverEngine>(std::move(input),spectrum,channels.front(),nullptr);
        for (int id=1;id<int(channels.size());++id) {
            if (!engine->setChannelParams(id,channels[id])) throw std::runtime_error(engine->lastError());
            engine->enableChannel(id,true);
        }
        if (!engine->start(false)) throw std::runtime_error(engine->lastError());
    }
    void poll() {
        if (!engine || !error.isEmpty()) return;
        const auto s=engine->stats();
        if (!s.running) {
            error=QString::fromStdString(s.error);
            if (error.isEmpty()) error="Receiver stopped";
            return;
        }
        maxFill=std::max(maxFill,s.ringFillPercent);
        if (s.elapsedSeconds<1) return;
        ++ticks;
        maxDsp=std::max(maxDsp,s.dspLoadPercent);
        maxFft=std::max(maxFft,s.fftLoadPercent);
        dsp+=s.dspLoadPercent;
        fft+=s.fftLoadPercent;
    }
    QJsonObject finish(int index) {
        QJsonObject out{{"index",index},{"driver",driver},{"hardware",hardware},{"fft_size",int(spectrum.fftSize)},
            {"requested_rate",settings.sampleRate},{"requested_center_hz",settings.centerFrequency},
            {"vfos",int(channels.size())},{"driver_buffers","default"},{"passed",false}};
        if (!error.isEmpty()) out["error"]=error;
        if (!engine) return out;
        const auto s=engine->stats();
        engine->stop();
        if (!s.error.empty()) out["error"]=QString::fromStdString(s.error);
        const auto& l=s.fftPublication;
        out["rate"]=s.source.sampleRate;
        out["center_hz"]=s.source.centerFrequency;
        out["elapsed_s"]=s.elapsedSeconds;
        out["samples"]=qint64(s.samplesRead);
        out["delivered_sps"]=s.samplesRead/std::max(.001,s.elapsedSeconds);
        out["overflows"]=qint64(s.sourceOverflows);
        out["lost_samples"]=qint64(s.samplesDropped);
        out["iq_gaps"]=qint64(s.iqGapCount);
        out["fft_frames"]=qint64(s.spectrumFrames);
        out["display_queue_lost"]=qint64(s.spectrumQueueDropped);
        out["skipped_fft"]=qint64(s.skippedFftWindows);
        out["pfb_bins"]=s.bankBins;
        out["pfb_oversampling"]=s.bankOversampling;
        out["pfb_vfos"]=s.bankChannels;
        out["dsp_load_avg_pct"]=dsp/std::max(1u,ticks);
        out["dsp_load_max_pct"]=maxDsp;
        out["fft_load_avg_pct"]=fft/std::max(1u,ticks);
        out["fft_load_max_pct"]=maxFft;
        out["dsp_queue_max_pct"]=maxFill;
        out["recent_fft_publication_ms"]=QJsonObject{{"p50",l.p50Ms},{"p95",l.p95Ms},{"p99",l.p99Ms},{"count",int(l.samples)}};
        out["passed"]=!out.contains("error") && s.running && s.samplesRead>=s.source.sampleRate*s.elapsedSeconds*.80 &&
            s.spectrumFrames>0 && !s.samplesDropped && !s.sourceOverflows && !s.iqGapCount &&
            !s.spectrumQueueDropped && !s.skippedFftWindows && s.lastBlockAgeMs>=0 && s.lastBlockAgeMs<1500;
        return out;
    }
};
}
int runReceiverBenchmark(const QString& planFile,const QString& reportFile) {
    QFile report(reportFile);
    if (!report.open(QFile::WriteOnly|QFile::NewOnly)) return 2;
    QJsonObject result{{"version",QCoreApplication::applicationVersion()},
        {"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"os",QSysInfo::prettyProductName()},
        {"passed",false},{"audio_output",false},{"recording",false}};
    try {
        QFile plan(planFile);
        if (!plan.open(QFile::ReadOnly) || plan.size()>65536) throw std::runtime_error("Cannot read plan");
        const auto root=QJsonDocument::fromJson(plan.readAll()).object();
        const auto devices=root["receivers"].toArray();
        const int seconds=root["seconds"].toInt();
        if (devices.isEmpty() || devices.size()>8 || seconds<3 || seconds>3600)
            throw std::runtime_error("Expected 1-8 receivers and 3-3600 seconds");
        std::vector<Target> targets;
        QSet<QString> selectors;
        for (const auto& item:devices) {
            const auto entry=item.toObject();
            const auto selector=entry["device"].toString().trimmed();
            const auto rate=entry["rate"].toDouble();
            const auto center=entry["center_hz"].toDouble();
            const auto n=entry["fft"].toInt(16384);
            const auto offsets=entry["offsets_hz"].toArray();
            if (selector.isEmpty() || selectors.contains(selector) || !(rate>=48000 && rate<=1e8) ||
                !validReceiveFrequency(center) || offsets.isEmpty() || offsets.size()>kMaxVfos ||
                n<kMinDisplayFftSize || n>kMaxFftSize || !std::has_single_bit(unsigned(n)))
                throw std::runtime_error("Invalid or duplicate receiver, FFT size or VFO list");
            selectors.insert(selector);
            auto& t=targets.emplace_back();
            t.spectrum.fftSize=n;
            t.spectrum.gpuFft=false;
            t.settings.deviceArgs=selector.toStdString();
            t.settings.centerFrequency=center;
            t.settings.sampleRate=rate;
            t.settings.gain=entry["gain_db"].toDouble(20);
            for (const auto& offset:offsets) {
                if (!offset.isDouble() || std::abs(offset.toDouble())+6250>rate*.5)
                    throw std::runtime_error("A 12.5 kHz NFM channel would exceed the requested passband");
                auto& channel=t.channels.emplace_back();
                channel.offsetHz=offset.toDouble();
                channel.squelchEnabled=false;
            }
        }
        // Start each independent radio and retain all successful streams for
        // a common interval, even if another device was unavailable.
        bool any=false,passed=true;
        for (auto& t:targets) {
            try { t.start();any=true; }
            catch (const std::exception& e) { t.error=QString::fromUtf8(e.what()); }
        }
        auto next=Clock::now();
        if (any) for (int i=0;i<seconds*4;++i) {
            next+=std::chrono::milliseconds(250);
            std::this_thread::sleep_until(next);
            for (auto& t:targets) t.poll();
        }
        QJsonArray rows;
        for (auto& t:targets) {
            const auto row=t.finish(int(rows.size()));
            rows.append(row);
            passed&=row["passed"].toBool();
        }
        result["receivers"]=rows;
        result["common_seconds"]=seconds;
        result["passed"]=passed;
    } catch (const std::exception& e) {result["error"]=QString::fromUtf8(e.what());}
    const auto json=QJsonDocument(result).toJson();
    if (report.write(json)!=json.size() || !report.flush()) return 2;
    return result["passed"].toBool() ? 0 : 1;
}
} // namespace sdrx
