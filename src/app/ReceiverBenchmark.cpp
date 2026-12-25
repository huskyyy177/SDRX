// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/ReceiverBenchmark.h"
#include "core/ReceiverEngine.h"
#include "dsp/VectorAnalyzer.h"
#include "dsp/OfdmAnalyzer.h"
#include "dsp/DspUtil.h"
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif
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
struct Timing {
    std::vector<double> ms;
    void add(Clock::time_point start) {
        ms.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
    }
    QJsonObject report() {
        if (ms.empty()) return {};
        std::sort(ms.begin(),ms.end());
        return {{"p50",ms[ms.size()/2]},{"p95",ms[std::size_t(std::ceil(.95*ms.size()))-1]},
                {"max",ms.back()},{"count",int(ms.size())}};
    }
};

struct SignalMeasurements {
    bool enabled=false;
    Timing vsa,ofdm,scf;
    int vectorLocks=0,cpLocks=0,scfWindows=0,stereoTicks=0;
    double totalPower=0,peakPower=0;
    QJsonObject last;
    void sample(ReceiverEngine& engine,const EngineStats& stats) {
        stereoTicks+=stats.stereoLocked;
        auto reading=engine.takeProbe(0,ProbeTap::Ofdm);
        if (reading.samples.size()!=ChannelProbe::ofdmSize) return;
        // One contiguous filtered IF window. The VSA sees the first half,
        // CP timing and the two-dimensional SCF use the entire window.
        const std::span<const cf32> iq(reading.samples);
        double power=0;
        for (auto x:iq) {power+=std::norm(x);peakPower=std::max(peakPower,double(std::norm(x)));}
        totalPower+=power/iq.size();
        auto start=Clock::now();
        const auto v=analyzeVector(iq.first(ChannelProbe::vectorSize),reading.rate,{});
        vsa.add(start);
        start=Clock::now();
        const auto o=analyzeOfdm(iq,reading.rate);
        ofdm.add(start);
        start=Clock::now();
        const auto map=estimateScf(iq,reading.rate,{128,4});
        scf.add(start);
        vectorLocks+=v.state==VectorResult::State::Locked;
        cpLocks+=o.locked();
        scfWindows+=map.frames>0;
        last={{"if_rate",reading.rate},{"if_end_sample",qint64(reading.end)},{"if_generation",qint64(reading.generation)},
              {"papr_db",o.paprDb},{"cyclic_peak_hz",o.cyclicHz},{"cyclic_peak_db",o.cyclicDb},
              {"scf_bins",map.bins},{"scf_frames",map.frames},{"scf_rbw_hz",map.rbwHz},
              {"scf_alpha_step_hz",map.alphaHz},{"scf_bin_hz",map.binHz}};
        if (map.peak>=0) {
            last["scf_peak_offset_hz"]=map.frequency(map.peak%map.bins);
            last["scf_peak_alpha_hz"]=map.alpha(map.peak/map.bins);
            last["scf_peak_msc"]=map.coherence[map.peak];
            last["scf_peak_dbfs_per_hz"]=powerToDb(std::abs(map.density[map.peak]));
        }
        if (v.state==VectorResult::State::Locked) {
            last["vector_mode"]=int(v.mode);
            last["vector_evm_pct"]=v.evmPercent;
        }
        if (o.locked()) {last["useful"]=o.useful;last["prefix"]=o.prefix;}
    }
    QJsonObject report() {
        return {{"vsa_ms",vsa.report()},{"cp_and_cyclic_ms",ofdm.report()},{"scf_ms",scf.report()},
                {"vsa_locks",vectorLocks},{"cp_locks",cpLocks},{"scf_windows",scfWindows},
                {"vsa_samples",int(ChannelProbe::vectorSize)},{"ofdm_scf_samples",int(ChannelProbe::ofdmSize)},
                {"stereo_lock_polls",stereoTicks},{"if_mean_dbfs",powerToDb(totalPower/std::max<std::size_t>(1,vsa.ms.size()))},
                {"if_peak_dbfs",powerToDb(peakPower)},{"last_window",last}};
    }
};

#ifdef _WIN32
struct ProcessUse {
    double cpuAtStart=0;
    std::size_t minWorkingSet=SIZE_MAX,maxWorkingSet=0,maxPrivate=0;
    static double cpuSeconds() {
        FILETIME created,ended,kernel,user;
        if (!GetProcessTimes(GetCurrentProcess(),&created,&ended,&kernel,&user)) return -1;
        auto seconds=[](FILETIME t){return (4294967296.*t.dwHighDateTime+t.dwLowDateTime)*1.e-7;};
        return seconds(kernel)+seconds(user);
    }
    void poll() {
        PROCESS_MEMORY_COUNTERS_EX info{};
        if (GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&info),sizeof(info))) {
            minWorkingSet=std::min(minWorkingSet,std::size_t(info.WorkingSetSize));
            maxWorkingSet=std::max(maxWorkingSet,std::size_t(info.WorkingSetSize));
            maxPrivate=std::max(maxPrivate,std::size_t(info.PrivateUsage));
        }
    }
    QJsonObject report(double seconds) const {
        QJsonObject result;
        if (maxWorkingSet) {
            result["working_set_min_mib"]=minWorkingSet/1048576.;
            result["working_set_max_mib"]=maxWorkingSet/1048576.;
            result["private_max_mib"]=maxPrivate/1048576.;
        }
        const double cpu=cpuSeconds()-cpuAtStart;
        if (cpuAtStart>=0 && cpu>=0 && seconds>0) result["avg_cpu_cores"]=cpu/seconds;
        return result;
    }
};
#endif
struct Target {
    SignalMeasurements instruments;
    QString expectedHardware;
    RxBuffers buffers;
    double gain=0;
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
        if (!expectedHardware.isEmpty() && expectedHardware.compare(hardware,Qt::CaseInsensitive)!=0)
            throw std::runtime_error("Unexpected tuner");
        buffers=input->capabilities().buffers;
        gain=input->settings().gain;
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
        if (instruments.enabled) engine->requestProbe(0,tapBit(ProbeTap::Ofdm));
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
        if (instruments.enabled) instruments.sample(*engine,s);
    }
    QJsonObject finish(int index) {
        QJsonObject out{{"index",index},{"driver",driver},{"hardware",hardware},{"fft_size",int(spectrum.fftSize)},
            {"requested_rate",settings.sampleRate},{"requested_center_hz",settings.centerFrequency},
            {"vfos",int(channels.size())},{"driver_buffers",buffers.request.mode==RxBufferMode::Automatic ? "automatic" : "default"},{"passed",false}};
        if (!error.isEmpty()) out["error"]=error;
        if (!engine) return out;
        const auto s=engine->stats();
        engine->stop();
        if (!s.error.empty()) out["error"]=QString::fromStdString(s.error);
        const auto& l=s.fftPublication;
        out["rate"]=s.source.sampleRate;
        out["primary_mode"]=demodModeName(channels.front().mode);
        out["dial_hz"]=channels.front().tunedHz;
        out["bandwidth_hz"]=channels.front().bandwidthHz;
        out["gain_db"]=gain;
        out["hardware_agc"]=settings.automaticGain;
        out["bias_tee"]=settings.biasTee;
        out["buffer_fallback"]=buffers.fallback;
        out["mtu_samples"]=buffers.mtu;
        out["usb_interval_ms"]=buffers.intervalMs;
        out["avx2"]=s.avx2;
        out["gpu_fft"]=s.gpuFft;
        out["polls"]=int(ticks);
        if (instruments.enabled) out["instruments"]=instruments.report();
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
        const bool usable=!instruments.enabled || (instruments.scfWindows>0 &&
            instruments.scfWindows==int(instruments.vsa.ms.size()));
        out["passed"]=usable && !out.contains("error") && s.running && s.samplesRead>=s.source.sampleRate*s.elapsedSeconds*.80 &&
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
            t.instruments.enabled=entry["instruments"].toBool(false);
            t.expectedHardware=entry["tuner"].toString();
            if (entry["auto_buffer"].toBool()) t.settings.buffers.mode=RxBufferMode::Automatic;
            const auto primary=entry["primary_mode"].toString("NFM");
            if (primary!="NFM" && primary!="WFM") throw std::runtime_error("Expected NFM or WFM");
            for (const auto& offset:offsets) {
                const bool wide=t.channels.empty() && primary=="WFM";
                const double width=wide ? 180000. : 12500.;
                if (!offset.isDouble() || std::abs(offset.toDouble())+.5*width>rate*.5)
                    throw std::runtime_error("VFO exceeds the requested passband");
                auto& channel=t.channels.emplace_back();
                channel.mode=wide ? DemodMode::Wfm : DemodMode::Nfm;
                channel.bandwidthHz=width;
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
#ifdef _WIN32
        ProcessUse process;
        process.cpuAtStart=ProcessUse::cpuSeconds();
        const auto began=Clock::now();
#endif
        auto next=Clock::now();
        if (any) for (int i=0;i<seconds*4;++i) {
            next+=std::chrono::milliseconds(250);
            std::this_thread::sleep_until(next);
            for (auto& t:targets) t.poll();
#ifdef _WIN32
            process.poll();
#endif
        }
#ifdef _WIN32
        if (any) result["process"]=process.report(std::chrono::duration<double>(Clock::now()-began).count());
#endif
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
