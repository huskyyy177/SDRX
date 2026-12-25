// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/AppController.h"
#include "app/UiText.h"
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QtConcurrentRun>
#include <QFutureWatcher>
#include "app/AppControllerUtils.h"
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
#if SDRX_HAS_SOAPY
#include <SoapySDR/Registry.hpp>
#include <SoapySDR/Version.hpp>
#endif

namespace sdrx {
namespace {
QString checkedDriver(const std::string& name) {
    // Never export user/driver labels. They can include a serial, host or path.
    for (const auto* known:{"rtlsdr","airspy","sdrplay","hackrf","lime","plutosdr","uhd",
                            "bladerf","airspyhf","remote","audio","sdrx_controller_test"})
        if (!QString::fromStdString(name).compare(known,Qt::CaseInsensitive)) return known;
    return {};
}
QString checkedTuner(const std::string& key) {
    const auto name=QString::fromStdString(key).toUpper();
    for (const auto* model:{"E4000","FC0012","FC0013","FC2580","R820T","R828D"})
        if (name==model) return name;
    return {};
}
QByteArray encode(const QVariantMap& data) {
    return QJsonDocument(QJsonObject::fromVariantMap(data)).toJson(QJsonDocument::Indented);
}
} // namespace

QVariantMap AppController::receiverCheck() const {
    const auto& caps=deviceCapabilities_;
    const auto& stats=lastStats_;
    const auto mode=demodModes().value(activeMode());
    const auto dial=activeFrequency(), width=activeBandwidth();
    const auto mid=dial+ifCenterShift(mode.toStdString(),width);
    const auto hardware=sourceIndex()==2;
    const auto driver=checkedDriver(caps.driverKey);
    const auto tuner=checkedTuner(caps.hardwareKey);
    QString state,label;
    bool moduleMissing=false;
    QVariantMap data{{"version",version()},{"receiver",qulonglong(receiverId_)},{"source",sourceId()},
        {"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"vfo",activeVfo()},
        {"mode",mode.startsWith("X-") ? QStringLiteral("plugin") : mode},
        {"dialHz",dial},{"centerHz",centerFrequency()},{"offsetHz",dial-centerFrequency()},
        {"lowerHz",mid-width*.5},{"upperHz",mid+width*.5},{"sampleRate",sampleRate()},
        {"samples",qulonglong(stats.samplesRead)},{"sourceOverflows",qulonglong(stats.sourceOverflows)},
        {"lostSamples",qulonglong(stats.samplesDropped)},{"gaps",qulonglong(stats.iqGapCount)},
        {"displayLost",qulonglong(stats.spectrumQueueDropped)},{"windowsSkipped",qulonglong(stats.skippedFftWindows)},
        {"fftFps",stats.fftFps},{"spectrumFps",stats.spectrumCadence.fps},{"displayGuard",stats.displayGuard},
        {"frameGapP95Ms",stats.spectrumCadence.gapP95Ms},{"frameGapMaxMs",stats.spectrumCadence.gapMaxMs},
        {"mixLost",qulonglong(stats.mixDroppedFrames)},{"monitorUnderruns",qulonglong(stats.audioUnderruns)},
        {"iqWriteLost",qulonglong(stats.iqProgress.droppedFrames)},{"audioWriteLost",qulonglong(stats.audioProgress.droppedFrames)},
        {"lastBlockAgeMs",stats.lastBlockAgeMs},{"tunePending",stats.tuning.pending},{"estimated",stats.tuning.estimated}};
    if (stats.lastBlockUtcMs)
        data["lastBlockUtc"]=QDateTime::fromMSecsSinceEpoch(stats.lastBlockUtcMs,QTimeZone::UTC).toString(Qt::ISODateWithMs);
    if (hardware) {
#if SDRX_HAS_SOAPY
        data["abi"]=QString::fromStdString(SoapySDR::getABIVersion());
        data["soapy"]=QString::fromStdString(SoapySDR::getLibVersion());
        const auto filter=soapyDriverFilter();
        if (!engine_ && !deviceRefreshing_) {
            try {
                const auto modules=SoapySDR::Registry::listMakeFunctions();
                moduleMissing=filter.isEmpty() ? modules.empty() : !modules.count(filter.toStdString());
            } catch (...) { moduleMissing=true; }
        }
#else
        moduleMissing=true;
#endif
        data["driver"]=driver;
        data["tuner"]=tuner;
        data["requestedRate"]=requestedSampleRate();
        data["requestedCenterHz"]=requestedCenterHz_;
        data["requestedGainDb"]=requestedGainDb_;
        data["requestedPpm"]=requestedPpm_;
        data["decimation"]=config_.source.decimation;
        data["agc"]=hardwareAgc() || config_.source.rtl_agc;
        data["biasT"]=config_.source.bias_tee;
        if (engine_ && caps.known && sourceOpenError_.isEmpty()) {
            const auto hardwareRate=sampleRate()*config_.source.decimation;
            const auto& b = caps.buffers;
            if (b.available()) {
                data["bufferMode"] = int(b.request.mode);
                data["bufferFallback"] = b.fallback;
                if (b.size) {
                    data["bufferSize"] = b.size;
                    data["bufferUnit"] = b.bytes ? "B" : "Sa";
                }
                if (b.depth) data["bufferCount"] = b.depth;
                if (b.mtu) data["streamMtuSamples"] = b.mtu;
                if (b.rtl && b.mtu) data["rtlBufferReadbackBytes"] = 2 * b.mtu;
                if (b.intervalMs > 0) data["estimatedBufferMs"] = b.intervalMs;
            }
            data["readbackRate"]=hardwareRate;
            data["loHz"]=centerFrequency()-(config_.source.frequency_shift_enabled ? config_.source.frequency_shift_hz : 0.);
            if (caps.gainSupported && !hardwareAgc()) data["gainDb"]=deviceGain();
            if (caps.ppmSupported) data["ppm"]=devicePpm();
            data["quantized"]=std::abs(hardwareRate-requestedSampleRate())>.01 ||
                std::abs(centerFrequency()-requestedCenterHz_)>.01 ||
                (caps.gainSupported && !hardwareAgc() && std::abs(deviceGain()-requestedGainDb_)>.001) ||
                (caps.ppmSupported && std::abs(devicePpm()-requestedPpm_)>.001);
            if (caps.gainSupported) {
                data["gainMin"]=caps.gainMinimum; data["gainMax"]=caps.gainMaximum;
                data["gainStep"]=caps.gainStep;
            }
            if (driver=="rtlsdr" && !config_.source.direct_sampling) {
                for (const auto& stage : caps.gainStages) {
                    if (stage.name!="TUNER") continue;
                    data["tunerGainMin"]=stage.range.minimum;
                    data["tunerGainMax"]=stage.range.maximum;
                    const auto it=deviceFrontend_.gainStages.find(stage.name);
                    if (!hardwareAgc() && it!=deviceFrontend_.gainStages.end()) data["tunerGainDb"]=it->second;
                    if (!stage.steps.empty()) {
                        QVariantList values;
                        for (double db : stage.steps) values.append(db);
                        data["referenceGainDb"]=values;
                    }
                }
            }
        }
    }
    const auto failure=sourceOpenError_+" "+QString::fromStdString(stats.error);
    if (hardware && deviceRefreshing_) {state="probing";label=uiText("正在搜索设备");}
    else if (hardware && moduleMissing) {state="missing_module";label=uiText("未加载接收驱动模块");}
    else if (hardware && (!engine_ || !sourceOpenError_.isEmpty()) &&
             (failure.contains("busy",Qt::CaseInsensitive) || failure.contains("claim",Qt::CaseInsensitive)
             || failure.contains("占用") || failure.contains("in use",Qt::CaseInsensitive))) {
        state="busy";label=uiText("设备被占用或接口不可用");
    } else if (!sourceOpenError_.isEmpty() || (!engine_ && hardware && deviceIndex_>=0)) {
        state="open_failed";label=uiText("打开失败，请查看本机日志");
    } else if (!engine_) {state="no_source";label=uiText("未连接");}
    else if (!stats.error.empty() && !stats.running) {state="stopped_error";label=uiText("接收异常停止");}
    else if (!running_) {state="idle";label=uiText("已停止");}
    else if (stats.tuning.pending) {state="settling";label=uiText("正在等待调谐生效");}
    else if (!stats.samplesRead) {state="first_block";label=uiText("等待首个 IQ 块");}
    else if (stats.lastBlockAgeMs>1000) {state="stalled";label=uiText("超过一秒未收到 IQ");}
    else {state="receiving";label=uiText("接收中");}
    data["state"]=state;
    data["status"]=label;
    return data;
}

bool AppController::saveReceiverCheck(const QUrl& url) const {
    if (!url.isLocalFile()) return false;
    QFile file(url.toLocalFile());
    if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return false;
    const auto bytes=encode(receiverCheck());
    if (file.write(bytes)==bytes.size() && file.flush()) return true;
    file.remove();
    return false;
}
void AppController::copyReceiverCheck() const {
    if (auto* clipboard=QGuiApplication::clipboard())
        clipboard->setText(QString::fromUtf8(encode(receiverCheck())));
}

QVariantList AppController::pluginCatalog() const {
    const auto workers=pluginManager_.health();
    QVariantList entries;
    for (const auto& item:pluginManager_.inventory()) {
        QStringList roles;
        if (item.capabilities & SDRX_CAP_AUDIO_PROCESSOR) roles<<uiText("音频");
        if (item.capabilities & SDRX_CAP_CHANNEL_DECODER) roles<<uiText("解码");
        if (item.capabilities & SDRX_CAP_IF_PROCESSOR) roles<<"IF";
        for (const auto& mode:item.modes) roles<<QString::fromStdString(mode);
        QString state;
        if (item.state=="disabled") state=uiText("已禁用");
        else if (item.state=="architecture") state=uiText("需要有效的 x64 DLL");
        else if (item.state=="abi") state=uiText("不兼容的 ABI 或入口");
        else if (item.state=="dependency") state=uiText("无法加载 DLL 或其依赖");
        else if (item.state=="ready") state=uiText("就绪");
        else state=uiText("工作进程启动失败");
        double peak=0;
        std::uint64_t bypass=0,timeout=0,drops=0;
        for (const auto& w:workers) if (!item.description.empty() && w.name==item.description) {
            peak=std::max(peak,w.peakMs); bypass+=w.bypassed; timeout+=w.timeouts; drops+=w.dropped;
            if (!w.alive) state=uiText("已退出，处理已旁路");
        }
        bool inUse=false;
        for (const auto& id:item.modes) for (int i=0;i<kMaxVfos;++i)
            if (config_.hasVfo(i) && (i ? config_.auxiliary(i).mode : config_.demod.mode)==id) inUse=true;
        entries.append(QVariantMap{{"file",QString::fromStdString(item.file)},{"enabled",item.enabled},
            {"name",QString::fromStdString(item.description).section('\n',0,0)},{"state",state},
            {"roles",roles.join(" · ")},{"abi",item.capabilities ? SDRX_PLUGIN_ABI_VERSION:0u},{"inUse",inUse},
            {"peakMs",peak},{"bypasses",qulonglong(bypass)},{"timeouts",qulonglong(timeout)},{"drops",qulonglong(drops)}});
    }
    return entries;
}

bool AppController::setPluginEnabled(const QString& file,bool enable) {
    if (running_ || pluginScanBusy_ || !config_.writable) return false;
    const auto catalog=pluginCatalog();
    auto it=std::find_if(catalog.begin(),catalog.end(),[&](const auto& v){return v.toMap()["file"]==file;});
    if (it==catalog.end() || it->toMap()["inUse"].toBool() || it->toMap()["enabled"].toBool()==enable) return false;
    auto disabled=config_.disabledPlugins;
    std::erase_if(disabled,[&](const auto& name){return file.compare(QString::fromStdString(name),Qt::CaseInsensitive)==0;});
    if (!enable) disabled.push_back(file.toStdString());
    const auto directory=controller_detail::fsPath(QDir(QCoreApplication::applicationDirPath()).filePath("plugins"));
    using Scan=QFutureWatcher<std::shared_ptr<PluginManager>>;
    auto* job=new Scan(this);
    pluginScanBusy_=true;
    emit pluginCatalogChanged();
    connect(job,&Scan::finished,this,[this,job,disabled]{
        job->deleteLater();
        pluginScanBusy_=false;
        auto next=job->future().takeResult();
        bool compatible=bool(next) && !running_;
        if (compatible) {
            const auto modes=next->modes();
            for (int i=0;i<kMaxVfos;++i) if (config_.hasVfo(i)) {
                const auto& mode=i ? config_.auxiliary(i).mode : config_.demod.mode;
                if (mode.starts_with("X-") && std::none_of(modes.begin(),modes.end(),
                    [&](const auto& m){return m.id==mode;})) compatible=false;
            }
        }
        if (compatible) {
            if (engine_) engine_->stop(); // also join a naturally completed file worker
            pluginManager_.swapIsolated(*next);
            config_.disabledPlugins=disabled;
            scheduleSave();
            emit demodChanged();
        } else emit errorOccurred(uiText("接收状态或插件已改变，保留原设置"));
        // Reap the old helpers outside the UI thread.
        QThreadPool::globalInstance()->start([old=std::move(next)]() mutable {old.reset();});
        emit pluginCatalogChanged();
        refreshDiagnostics();
    });
    job->setFuture(QtConcurrent::run([directory,disabled]{
        auto next=std::make_shared<PluginManager>();
        try { next->scanIsolated(directory,disabled); }
        catch (...) {next.reset();}
        return next;
    }));
    return true;
}
} // namespace sdrx
