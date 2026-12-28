// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/UiText.h"
#include "app/GeoService.h"
#include "app/AppController.h"
#include "geo/MissionDocument.h"
#include "radio/NativeChannel.h"
#include "radio/Navigation.h"
#include "radio/Rotator.h"
#include "radio/SignalAnalysis.h"
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTimeZone>
#include <QUuid>
#include <QXmlStreamWriter>

namespace sdrx {
namespace {
QString iso(qint64 t) {return QDateTime::fromMSecsSinceEpoch(t,QTimeZone::UTC).toString(Qt::ISODateWithMs);}
QString newId() {return QUuid::createUuid().toString(QUuid::Id128);}
QVariantList segments(const QString& root,bool iq,qint64& total) {
    const QFileInfo file(root);
    const auto dir=file.dir();
    const auto base=file.completeBaseName();
    const auto suffix="."+file.suffix();
    QVariantList list;
    total=0;
    for (int i=1;i<=100000;++i) {
        const auto part=i==1 ? QString() : QString(".part%1").arg(i,3,10,QChar('0'));
        const auto path=dir.filePath(base+part+suffix);
        QFileInfo info(path);
        if (!info.isFile()) break;
        const auto meta=suffix==".sigmf-data" ? dir.filePath(base+part+".sigmf-meta") : path+".json";
        QVariantMap entry{{"path",path},{"bytes",info.size()}};
        if (QFileInfo::exists(meta)) entry["metadata"]=meta;
        if (iq && QFileInfo::exists(path+".geo.jsonl")) entry["track"]=path+".geo.jsonl";
        list<<entry;
        total+=info.size();
    }
    return list;
}

// A portable GDAL VRT for each 909-pixel image strip. Ground control points
// describe the curved SGP4 swath, which is not a six-coefficient affine map.
QString registerApt(const QString& image,const QString& orbit,const QString& utc,int lines,QVariantList& layers) {
    const auto start=QDateTime::fromString(utc,Qt::ISODateWithMs);
    if (!start.isValid() || start.timeSpec()==Qt::LocalTime) return uiText("缺少可靠的首行 UTC");
    radio::AptSwath grid;
    try {grid=radio::aptSwath(orbit,start,lines);}
    catch (const std::exception& e) {return QString::fromUtf8(e.what());}
    for (int band=0;band<2;++band) {
        auto path=image+(band==0 ? ".A.vrt" : ".B.vrt");
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return file.errorString();
        QXmlStreamWriter xml(&file);
        xml.setAutoFormatting(true);
        const auto dimensions=[&] {
            xml.writeAttribute("xSize","909");xml.writeAttribute("ySize",QString::number(lines));
        };
        xml.writeStartElement("VRTDataset");
        xml.writeAttribute("rasterXSize","909");xml.writeAttribute("rasterYSize",QString::number(lines));
        xml.writeStartElement("GCPList");
        xml.writeAttribute("Projection","EPSG:4326");
        xml.writeAttribute("dataAxisToSRSAxisMapping","2,1");
        for (int y=0;y<grid.rows;++y) for (int x=0;x<grid.columns;++x) {
            const auto& point=grid.points[y*grid.columns+x];
            xml.writeEmptyElement("GCP");
            xml.writeAttribute("Id",QString::number(y*grid.columns+x));
            xml.writeAttribute("Pixel",QString::number(909.*x/(grid.columns-1),'f',6));
            xml.writeAttribute("Line",QString::number(double(lines)*y/(grid.rows-1),'f',6));
            xml.writeAttribute("X",QString::number(point.x(),'f',9));
            xml.writeAttribute("Y",QString::number(point.y(),'f',9));
        }
        xml.writeEndElement();
        xml.writeStartElement("VRTRasterBand");xml.writeAttribute("dataType","Byte");xml.writeAttribute("band","1");
        xml.writeStartElement("SimpleSource");
        xml.writeStartElement("SourceFilename");xml.writeAttribute("relativeToVRT","1");
        xml.writeCharacters(QFileInfo(image).fileName());xml.writeEndElement();
        xml.writeTextElement("SourceBand","1");
        xml.writeEmptyElement("SrcRect");xml.writeAttribute("xOff",QString::number(86+1040*band));
        xml.writeAttribute("yOff","0");dimensions();
        xml.writeEmptyElement("DstRect");xml.writeAttribute("xOff","0");xml.writeAttribute("yOff","0");dimensions();
        xml.writeEndElement();xml.writeEndElement();xml.writeEndElement();
        if (xml.hasError() || !file.commit()) return file.errorString();
        layers<<path;
    }
    return {};
}
} // namespace

void GeoService::restoreJobs() {
    // A crash between closing the recorder and committing the report must
    // not turn a finished window into a failed acquisition on next launch.
    settings_.beginGroup("finalizing");
    const auto pending=settings_.childKeys();
    settings_.endGroup();
    for (const auto& id:pending) {
        const auto key="finalizing/"+id;
        const auto job=settings_.value(key).toMap();
        if (job.value("id")==id && archive_.mission(id).isEmpty()) saveReport(job);
        else settings_.remove(key);
    }
    jobs_=settings_.value("jobs").toList();
    for (auto& entry:jobs_) {
        auto j=entry.toMap();
        if (!j.contains("id")) j["id"]=newId();
        if (!j.contains("kind")) j["kind"]="sat";
        j["state"]="queued";
        entry=j;
    }
    auto interrupted=settings_.value("active").toMap();
    if (!interrupted.isEmpty()) {
        if (!interrupted.contains("id")) interrupted["id"]=newId();
        const auto id=interrupted["id"].toString();
        if (!pending.contains(id) && archive_.mission(id).isEmpty()) {
            interrupted["state"]="interrupted";interrupted["result"]=uiText("上一次运行非正常结束");
            saveReport(interrupted);
        }
        settings_.remove("inputs/"+id);
    }
    if (!jobs_.isEmpty() || !interrupted.isEmpty()) saveJobs();
    reports_=archive_.recentMissions();
}

void GeoService::finish(const QString& reason) {
    if (!automated()) return;
    auto& c=app_;
    collect();
    auto job=active_;
    const int id=job["vfo"].toInt();
    if (job.contains("pointed")) c.rotator_->stopMotion();
    if (job["state"]!="completed") job["state"]=reason==uiText("手动取消") ? "cancelled" :
        job.contains("iq") ? "interrupted" : job["end"].toLongLong()<=QDateTime::currentMSecsSinceEpoch() ? "expired" : "failed";
    job["result"]=reason;
    if (job.contains("started") && c.engine_ && generation_==c.engineGeneration_) {
        if (job.contains("tracking") && c.pass_ && c.pass_->tle==job["tle"].toString()) c.stopPassTracking();
        if (job.contains("iq") && c.engine_->iqSession()==job["iqSession"].toULongLong()) {
            // Sample the host arrival age before waiting on disk I/O. A UDP
            // receiver may still be open after the sender stopped entirely.
            const auto lastIqAgeMs=c.engine_->stats().lastBlockAgeMs;
            if (lastIqAgeMs>=0) job["lastIqAgeMs"]=lastIqAgeMs;
            c.engine_->stopIqRecording();
            const auto stats=c.engine_->stats();
            job["writtenBytes"]=qulonglong(stats.iqProgress.bytes);
            job["recordedSeconds"]=stats.iqProgress.seconds;
            job["writerDrops"]=qulonglong(stats.iqProgress.droppedFrames);
            job["unknownGaps"]=qulonglong(stats.iqProgress.unknownGaps);
            job["sourceOverflows"]=qulonglong(stats.sourceOverflows-job["overflowsBefore"].toULongLong());
            job["droppedSamples"]=qulonglong(stats.samplesDropped-job["droppedBefore"].toULongLong());
            if (!stats.recordingError.empty()) job["recordingError"]=QString::fromStdString(stats.recordingError);
            if (job["state"]=="completed" && (!stats.iqProgress.bytes || stats.iqProgress.droppedFrames || !stats.recordingError.empty())) {
                job["state"]="incomplete";job["result"]=uiText("IQ 写入不完整");
            } else if (job["state"]=="completed" &&
                       (job["sourceOverflows"].toULongLong() || job["droppedSamples"].toULongLong())) {
                job["state"]="incomplete";job["result"]=uiText("采集期间出现溢出或丢样");
            } else if (job["state"]=="completed" && lastIqAgeMs>1000) {
                job["state"]="incomplete";job["result"]=uiText("超过一秒未收到 IQ");
            } else if (job["state"]=="completed" && stats.iqProgress.unknownGaps) {
                job["state"]="incomplete";job["result"]=uiText("采集期间存在长度未知的 IQ 中断");
            }
        }
        if (job.contains("audioFile") && c.engine_->audioSession()==job["audioSession"].toULongLong()) c.engine_->stopAudioRecording();
        if (mounted_) {
            const auto stats=mounted_->reading();
            job["frames"]=qulonglong(stats.frames);
            job["decode"]=radio::decodeEvidence(job["mounted"].toString(),stats.frames,stats.rejected,mounted_->failed());
            job["decoderStatus"]=QString::fromStdString(stats.status);
            if (!stats.text.empty()) job["decodedText"]=QString::fromStdString(stats.text);
            if (!mounted_->outputPath().empty()) job["decoderFile"]=QString::fromStdU16String(mounted_->outputPath().u16string());
            if (mounted_->kind==radio::RxKind::Apt && stats.frames && c.engine_->nativeChannel(id)==mounted_) {
                const auto image=job["iq"].toString()+".png";
                const auto scan=c.aptSnapshot(id);
                if (!scan.isNull() && scan.save(image,"PNG")) {
                    job["image"]=image; job["imageUrl"]=QUrl::fromLocalFile(image).toString();job["lines"]=scan.height();
                    const auto utc=scan.text("sdrx:first_line_utc"),orbit=job["tle"].toString();
                    job["firstLineUtc"]=utc;job["estimatedUtc"]=stats.estimatedUtc;
                    if (!orbit.isEmpty()) {
                        QVariantList layers;
                        const auto error=registerApt(image,orbit,utc,scan.height(),layers);
                        if (error.isEmpty()) {
                            job["registered"]=layers;
                        } else job["registrationError"]=error;
                    }
                } else job["imageError"]=uiText("无法保存同步图像行");
            }
            if (c.engine_->nativeChannel(id)==mounted_) c.unmountReceiver(id);
        }
        collect();
        job["packets"]=active_.value("packets",0);job["identities"]=active_.value("identities",QStringList{});
        for (auto key:{"missedPackets","telemetryError"}) if (active_.contains(key)) job[key]=active_[key];
        const auto previous=job["oldSelection"].toInt();
        const bool selected=id==c.activeVfo();
        if (job.value("temporary").toBool() && c.config_.hasVfo(id) && !c.engine_->nativeChannel(id)) {
            c.removeVfo(id);
            if (selected && c.config_.hasVfo(previous)) c.setActiveVfo(previous);
        } else if (job.contains("tuned") && !job["closing"].toBool() && id==0 &&
                   !c.pass_ && !c.engine_->nativeChannel(0) && !c.scanning_ &&
                   (!c.recordingIq() || c.engine_->iqSession()==job["iqSession"].toULongLong())) {
            if (selected) {
                c.setCenterFrequency(job["oldCenter"].toDouble());
                if (!c.applyActivePreset(job["oldHz"].toDouble(),job["oldMode"].toString().toStdString(),job["oldWidth"].toDouble()))
                    job["restoreError"]=uiText("未能恢复原调谐");
                if (c.config_.hasVfo(previous)) c.setActiveVfo(previous);
            }
        }
        if (selected && job.contains("oldView") && !job["closing"].toBool()) c.setViewOffset(job["oldView"].toDouble());
        c.refreshStats();emit c.recordingChanged();
        if (!job["wasRunning"].toBool() && !job["closing"].toBool() && c.running() && !c.recordingAudio() && !c.recordingIq()) c.stop();
    }
    mounted_.reset();
    recentTracks_.clear();
    if (job.contains("iq") && !job.contains("analysis"))
        job["analysis"]=QVariantMap{{"error",job["state"]=="completed" ? "insufficient-samples" : "interrupted"}};
    settings_.remove("inputs/"+job["id"].toString());
    active_.clear();
    resetSurveyHistory();
    saveReport(job);
    checkpoint();armWindow();emit jobsChanged();
}

void GeoService::saveReport(QVariantMap job) {
    const auto id=job["id"].toString();
    const auto t=QDateTime::currentMSecsSinceEpoch();
    if (!job.contains("finished")) {job["finished"]=t;job["finishedUtc"]=iso(t);}
    job["windowStartUtc"]=iso(job.value("start").toLongLong());job["windowEndUtc"]=iso(job.value("end").toLongLong());
    job["version"]=app_.version();
    if (!job.contains("decode")) job["decode"]=radio::decodeEvidence({},0);
    for (auto key:{"iqSession","audioSession","last","pointed","tuned","tracking","oldHz","oldMode","oldWidth",
                   "oldCenter","oldView","oldSelection","closing","droppedBefore","overflowsBefore","retryAnalysis",
                   "settlingSamples","settlingStart"}) job.remove(key);
    const auto base=job.value("iq",QDir(app_.recordingDirectory()).filePath("mission_"+id)).toString();
    const auto db=QDir(app_.configDirectory_).filePath("geo.sqlite");
    const bool english=app_.uiLanguage()=="en";
    const auto pending="finalizing/"+id;
    settings_.setValue(pending,job);
    settings_.sync();
    ++finalizing_;
    emit jobsChanged();
    // The serial writer also owns the segment tracks. FIFO order lets the
    // manifest include them without blocking the next window on disk I/O.
    writer_.start([this,job=std::move(job),base,db,english,pending]() mutable {
        geo::Archive index(db);
        const auto trackError=trackErrors_.take(job.value("id").toString());
        if (!trackError.isEmpty()) job["segmentTrackError"]=trackError;
        if (job.contains("iq")) {
            qint64 bytes=0;
            job["segments"]=segments(base,true,bytes);job["iqBytes"]=bytes;
            if (job.contains("audioFile")) {
                job["audioSegments"]=segments(job["audioFile"].toString(),false,bytes);job["audioBytes"]=bytes;
            }
            if (job.value("packets").toLongLong()>0 || job.value("snapshotPackets").toLongLong()>0 ||
                job.value("kind")=="sat" || job.value("state")=="interrupted")
                index.exportMission(base,job);
        }
        QDir().mkpath(QFileInfo(base).absolutePath());
        const auto path=base+".report.json";
        job["report"]=path;
        auto save=[&](const QString& key,const QByteArray& bytes) {
            QSaveFile file(job.value(key).toString());
            if (file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit()) return true;
            job.remove(key);
            job[key+"Error"]=file.errorString();
            return false;
        };
        job["html"]=base+".report.html";
        save("html",geo::missionDocument(job,english));
        const bool saved=save("report",QJsonDocument::fromVariant(job).toJson());
        const bool indexed=index.indexMission(job);
        QMetaObject::invokeMethod(this,[this,pending,job=std::move(job),indexed,saved,path] {
            --finalizing_;
            if (indexed) {
                settings_.remove(pending);
                settings_.sync();
                reports_=archive_.recentMissions();
            }
            if (job.contains("registered") && !closing_)
                emit aptReady(QUrl::fromLocalFile(job["image"].toString()),job["tle"].toString(),job["firstLineUtc"].toString());
            if (!automated() || !indexed || !saved)
                message(job["result"].toString()+(saved ? " · "+path : uiText(" · 报告写入失败"))+(indexed ? "" : uiText(" · 索引更新失败")));
            emit reportsChanged();emit jobsChanged();
        },Qt::QueuedConnection);
    });
}
QVariantMap GeoService::report(const QString& id) {return archive_.mission(id);}
QVariantList GeoService::searchReports(QString term,int offset) {
    return archive_.recentMissions(100,std::max(0,offset),term.trimmed().left(128));
}
QVariantList GeoService::missionEvents(const QString& id,int limit,int offset) {
    return archive_.missionEvents(id,std::clamp(limit,1,200),std::max(0,offset));
}
bool GeoService::openReport(const QString& id) {
    const auto item=report(id);
    const auto path=item["html"].toString();
    const QFileInfo info(path);
    if (!path.endsWith(".report.html") || !info.isFile() || info.isSymLink() ||
        !QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
        message(uiText("无法打开本地任务报告"));return false;
    }
    return true;
}
bool GeoService::replay(const QString& id,int segment) {
    const auto job=report(id);
    const auto parts=job["segments"].toList();
    auto path=parts.isEmpty() && !segment ? job["iq"].toString() : parts.value(segment).toMap().value("path").toString();
    if (path.isEmpty()) {message(uiText("找不到指定的 IQ 分卷"));return false;}
    if (automated() || app_.recordingIq() || app_.recordingAudio() || app_.daily_ || app_.txBusy_ ||
        app_.pass_ || app_.scanning_ || !QFileInfo(path).isFile() || QFileInfo(path).isSymLink()) {
        message(uiText("接收器忙或原始 IQ 不存在"));return false;
    }
    if (path.endsWith(".sigmf-data")) {
        path=path.chopped(4)+"meta";
        if (!QFileInfo(path).isFile() || QFileInfo(path).isSymLink()) {message(uiText("SigMF 元数据不可用"));return false;}
    }
    app_.loadWavFile(QUrl::fromLocalFile(path));
    if (app_.sourceIndex()!=1 || QFileInfo(app_.wavPath())!=QFileInfo(path)) {message(uiText("无法加载录制"));return false;}
    app_.setActiveVfo(0);
    if (!app_.applyActivePreset(job["hz"].toDouble(),job.value("actualMode",job["mode"]).toString().toStdString(),
                                job.value("actualWidth",12500.).toDouble())) {message(uiText("无法恢复录制时的调谐"));return false;}
    if (!app_.running()) app_.start();
    message(app_.running() ? uiText("正在回放 · ")+path : uiText("录制回放启动失败"));
    return app_.running();
}
} // namespace sdrx
