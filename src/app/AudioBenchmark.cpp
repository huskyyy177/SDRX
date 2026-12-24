// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/AudioBenchmark.h"
#include "analysis/AnalysisEngine.h"
#include "audio/AnalysisInput.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace sdrx {
namespace {
using namespace audio;
using ImdState=measurement::Intermodulation::State;

double number(const QJsonObject& obj,const char* key,double fallback,double low,double high) {
    if (!obj.contains(key)) return fallback;
    const auto v=obj[key].toDouble(missing);
    if (!(v>=low && v<=high)) throw std::runtime_error(std::string("Invalid ")+key);
    return v;
}

int integer(const QJsonObject& obj,const char* key,int fallback,int low,int high) {
    const auto v=number(obj,key,fallback,low,high);
    if (v!=std::round(v)) throw std::runtime_error(std::string("Expected integer ")+key);
    return int(v);
}

struct Readings {
    QMap<QString,std::vector<double>> traces;
    bool pair=false,clipped=false,unlocked=false;
    int windows=0,valid=0;
    void add(const Frame& f) {
        ++windows;
        clipped|=f.levels.clipped || f.overloaded;
        if ((pair && f.intermod.state!=ImdState::Measured) || (!pair && f.tone.state!=ToneState::Locked)) {
            if (valid) unlocked=true;
            return;
        }
        ++valid;
        auto put=[&](const QString& key,double x) {
            if (std::isfinite(x)) traces[key].push_back(x);
        };
        put("rms_dbfs",f.levels.selected.rmsDb);
        put("peak_dbfs",f.levels.selected.peakDb);
        if (pair) {
            const auto& v=f.intermod;
            put("f1_hz",v.first.hz);
            put("f2_hz",v.second.hz);
            put("lower_im3_dbc",v.lowerDbc);
            put("upper_im3_dbc",v.upperDbc);
            put("imd3_percent",v.imdPercent);
        } else {
            const auto& v=f.tone;
            put("frequency_hz",v.frequencyHz);
            put("thd_percent",v.thdPercent);
            put("thdn_percent",v.thdnPercent);
            put("snr_db",v.snrDb);
            put("sinad_db",v.sinadDb);
            for (unsigned h=2;h<=v.lastHarmonic && h<=10;++h)
                put(QString("h%1_dbc").arg(h),v.harmonicsDbc[h-2]);
        }
    }
    void summarize(QJsonObject& row,const QJsonObject& limits) {
        row["windows"]=windows;
        row["locked_windows"]=valid;
        QJsonArray failures;
        if (clipped) failures.append("Clipping");
        if (valid<3) failures.append("Fewer than three locked windows");
        if (unlocked) failures.append("Lock lost during measurement");
        QJsonObject median,minimum,maximum;
        for (auto it=traces.begin();it!=traces.end();++it) {
            auto& v=it.value();
            if (int(v.size())!=valid) continue;
            std::sort(v.begin(),v.end());
            median[it.key()]=.5*(v[(v.size()-1)/2]+v[v.size()/2]);
            minimum[it.key()]=v.front();
            maximum[it.key()]=v.back();
        }
        for (auto it=limits.begin();it!=limits.end();++it) {
            const auto range=it.value().toArray();
            if (range.size()!=2 || (!range[0].isNull() && !range[0].isDouble()) ||
                (!range[1].isNull() && !range[1].isDouble()) ||
                (range[0].isNull() && range[1].isNull()) ||
                (range[0].isDouble() && range[1].isDouble() && range[0].toDouble()>range[1].toDouble()))
                throw std::runtime_error("Invalid limit, expected [lower, upper] with one optional null");
            if (!median.contains(it.key())) failures.append(it.key()+" unavailable");
            else if ((range[0].isDouble() && minimum[it.key()].toDouble()<range[0].toDouble()) ||
                     (range[1].isDouble() && maximum[it.key()].toDouble()>range[1].toDouble()))
                failures.append(it.key()+" out of range");
        }
        row["limits"]=limits;
        row["median"]=median;
        row["minimum"]=minimum;
        row["maximum"]=maximum;
        row["failures"]=failures;
        row["passed"]=failures.isEmpty();
    }
};

QJsonObject measure(const QDir& base,const QJsonObject& item) {
    QJsonObject row{{"name",item["name"].toString()},{"passed",false}};
    try {
        static const QStringList keys={"name","internal","rate","fft","seconds","file","start_s","channel",
            "level_dbfs","harmonic_percent","noise_dbfs","tone_hz","tones_hz","limits"};
        for (auto it=item.begin();it!=item.end();++it)
            if (!keys.contains(it.key())) throw std::runtime_error(("Unknown setting "+it.key()).toStdString());
        const bool internal=item["internal"].toBool();
        if (internal==item.contains("file") || (item.contains("internal") && !item["internal"].isBool()))
            throw std::runtime_error("Specify a file or set internal to true");
        if (item.contains("limits") && !item["limits"].isObject()) throw std::runtime_error("Expected limits object");
        const auto seconds=number(item,"seconds",1.,.05,60.);
        Settings s;
        s.fftSize=integer(item,"fft",8192,4096,16384);
        s.averages=1;
        std::unique_ptr<AnalysisInput> file;
        if (internal) {
            if (item.contains("start_s") || item.contains("channel"))
                throw std::runtime_error("Channel and start time apply to files only");
            s.sampleRate=integer(item,"rate",48000,8000,192000);
            s.generator.enabled=true;
            s.generator.levelDb=number(item,"level_dbfs",-12,-60,-3);
            s.generator.harmonicPercent=number(item,"harmonic_percent",0,0,5);
            s.generator.noiseDb=number(item,"noise_dbfs",-120,-120,-40);
            row["level_dbfs"]=s.generator.levelDb;
        } else {
            for (auto key:{"rate","level_dbfs","harmonic_percent","noise_dbfs"})
                if (item.contains(key)) throw std::runtime_error("Files use the original samples and sample rate");
            const auto path=item["file"].toString();
            const QFileInfo info(base.absoluteFilePath(path));
            const auto ext=info.suffix().toLower();
            if (path.isEmpty() || (ext!="wav" && ext!="flac") || !info.isFile())
                throw std::runtime_error("Expected an existing WAV or FLAC file");
            const auto channel=integer(item,"channel",1,1,32);
            AnalysisInputOptions opt;
            opt.kind=AnalysisInputOptions::Kind::File;
            opt.file=std::filesystem::path(info.absoluteFilePath().toStdU16String());
            opt.left=opt.right=unsigned(channel-1);
            file=std::make_unique<AnalysisInput>(opt);
            const auto start=number(item,"start_s",0,0,file->duration());
            if (start+seconds>file->duration()+.5/file->rate() || (start>0 && !file->seek(start)))
                throw std::runtime_error("Requested interval falls outside file");
            s.sampleRate=file->rate();
            row["file"]=info.fileName();
            row["channel"]=channel;
            row["start_s"]=file->position();
        }
        row["internal"]=internal;
        row["rate"]=int(s.sampleRate);
        row["fft"]=int(s.fftSize);
        row["seconds"]=seconds;
        Readings readings;
        readings.pair=item.contains("tones_hz");
        if (readings.pair==item.contains("tone_hz")) throw std::runtime_error("Specify tone_hz or tones_hz");
        if (readings.pair) {
            auto pair=item["tones_hz"].toArray();
            if (pair.size()!=2 || !(pair[0].toDouble()>=10 && pair[0].toDouble()<pair[1].toDouble() &&
                pair[1].toDouble()<.5*s.sampleRate) || item.contains("harmonic_percent") || item.contains("noise_dbfs"))
                throw std::runtime_error("Expected two ascending in-band frequencies and no single-tone options");
            s.generator.kind=Excitation::TwoTone;
            s.imdFirstHz=s.generator.firstHz=pair[0].toDouble();
            s.imdSecondHz=s.generator.lastHz=pair[1].toDouble();
            row["tones_hz"]=pair;
        } else {
            s.testHz=number(item,"tone_hz",0,20,std::min(9900.,s.sampleRate*.5-1));
            row["tone_hz"]=s.testHz;
            if (internal) {
                row["harmonic_percent"]=s.generator.harmonicPercent;
                row["noise_dbfs"]=s.generator.noiseDb;
            }
        }
        AnalysisEngine engine(s);
        const auto consume=[&](FramePtr frame,Line line) {
            if (line.boundary==Boundary::InvalidSample) throw std::runtime_error("Invalid PCM sample");
            if (frame) readings.add(*frame);
        };
        auto remaining=std::uint64_t(std::llround(seconds*s.sampleRate));
        if (internal) engine.referenceFrames(remaining,consume);
        else {
            Packet packet;
            while (remaining) {
                const auto n=file->readFile(packet,unsigned(std::min<std::uint64_t>(remaining,Packet::capacity)));
                if (!n) throw std::runtime_error("File ended before measurement completed");
                for (unsigned i=0;i<n;++i) if (std::abs(packet.signal[i].left)>=1.f) readings.clipped=true;
                engine.push(packet,consume);
                remaining-=n;
            }
        }
        readings.summarize(row,item["limits"].toObject());
    } catch (const std::exception& e) {
        row["error"]=QString::fromUtf8(e.what());
    }
    return row;
}
} // namespace

int runAudioBenchmark(const QString& planFile,const QString& reportFile) {
    QFile report(reportFile);
    if (!report.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return 2;
    QJsonObject result{{"version",QCoreApplication::applicationVersion()},{"passed",false},
        {"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"audio_output",false}};
    try {
        QFile file(planFile);
        if (!file.open(QIODevice::ReadOnly) || file.size()>1024*1024) throw std::runtime_error("Cannot read audio plan");
        const auto root=QJsonDocument::fromJson(file.readAll()).object();
        const auto rows=root["measurements"].toArray();
        if (root.size()!=1 || rows.isEmpty() || rows.size()>256)
            throw std::runtime_error("Expected 1 to 256 measurements");
        QJsonArray results;
        int failed=0;
        const auto base=QFileInfo(planFile).absoluteDir();
        for (const auto& entry:rows) {
            auto task=entry.toObject();
            auto steps=task.take("steps");
            const auto list=steps.isUndefined() ? QJsonArray{QJsonObject{}} : steps.toArray();
            if (list.isEmpty() || results.size()+list.size()>256)
                throw std::runtime_error("Expected 1 to 256 steps in total");
            for (const auto& v:list) {
                if (!v.isObject()) throw std::runtime_error("Expected a step object");
                auto point=task;
                const auto step=v.toObject();
                for (auto it=step.begin();it!=step.end();++it) point.insert(it.key(),it.value());
                const auto row=measure(base,point);
                if (!row["passed"].toBool()) ++failed;
                results.append(row);
            }
        }
        result["measurements"]=results;
        result["failed"]=failed;
        result["passed"]=failed==0;
    } catch (const std::exception& e) {result["error"]=QString::fromUtf8(e.what());}
    const auto json=QJsonDocument(result).toJson();
    if (report.write(json)!=json.size() || !report.flush()) return 2;
    return result["passed"].toBool() ? 0 : 1;
}
} // namespace sdrx
