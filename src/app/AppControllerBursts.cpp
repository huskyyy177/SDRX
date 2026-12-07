#include "app/AppController.h"
#include "app/RigControl.h"
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QJsonDocument>
#include <QJsonObject>
#include "app/AppControllerUtils.h"
#include <QDir>
namespace sdrx {
QVariantMap AppController::burstCapture() const {
    QStringList active;
    for (const auto& [id,c]:burstChannels_) active << QString("%1: %2").arg(QChar('A'+id)).arg(formatFrequency(c.hz));
    return {{"armed",burstArmed_},{"count",burstCount_},{"active",active}};
}
void AppController::clearBursts() {
    burstArmed_=false; if (engine_) for (auto& [id,c]:burstChannels_) engine_->endCaptureChannel(id);
    burstChannels_.clear(); burstDetector_.reset();
}
bool AppController::armBursts(bool enable,const QString& mode,int margin,int limit) {
    if (enable && (!receiveReady() || scanning_ || daily_ || (mode!="NFM" && mode!="AM") || margin<8 || margin>50 || limit<1 || limit>4 || !QDir().mkpath(recordingDirectory()))) return false;
    clearBursts();
    if (enable) { burstTime_.start(); burstCenter_=centerFrequency(); burstArmed_=true; burstMode_=mode; burstMargin_=margin; burstMax_=limit; burstCount_=0; }
    emit statsChanged(); return true;
}
void AppController::processBursts(const SpectrumFrame& f) {
    if (!engine_ || !running_ || scanning_ || !receiveReady() || f.centerFrequency!=burstCenter_ || centerFrequency()!=burstCenter_) { clearBursts(); return; }
    const auto now=burstTime_.elapsed()*.001, width=burstMode_=="AM" ? 10000. : 12500.;
    burstDetector_.observe(f,width,float(burstMargin_),now);
    for (auto it=burstChannels_.begin();it!=burstChannels_.end();) {
        auto& c=it->second;
        for (auto p:burstDetector_.present) if (std::abs(p.hz-c.hz)<width*.7) { c.seen=now; break; }
        if (now-c.seen>1.3 || now-c.began>=60) { engine_->endCaptureChannel(it->first); it=burstChannels_.erase(it); } else ++it;
    }
    for (auto peak:burstDetector_.rising) {
        if (int(burstChannels_.size())>=burstMax_ || burstCount_>=1000) break;
        int id=kMaxVfos-1; while (id>=2 && (config_.hasVfo(id)||burstChannels_.contains(id)||id==trunkVoice_)) --id;
        if (id<2) break;
        auto p=demodParamsFromConfig(); p.mode=burstMode_=="AM"?DemodMode::Am:DemodMode::Nfm;
        p.bandwidthHz=width; p.tunedHz=std::round(peak.hz); p.offsetHz=p.tunedHz-centerFrequency(); p.volume=1; p.squelchEnabled=false; p.snrSquelch=false; p.subtone={}; p.ifSettings={};
        const auto path=recordingFilePath("burst_"+QString(QChar('A'+id)),p.tunedHz);
        if (!engine_->startCaptureChannel(id,p,controller_detail::fsPath(path))) { clearBursts(); emit errorOccurred(uiText("自动捕获无法打开通道或录音文件")); return; }
        burstChannels_[id]={p.tunedHz,now,now}; ++burstCount_;
    }
}

int AppController::trunkPort() const { return trunkRig_ ? trunkRig_->port() : 0; }
void AppController::clearTrunk() {
    if (auto* reply=std::exchange(trunkEvents_,nullptr)) {
        QObject::disconnect(reply,nullptr,this,nullptr);
        reply->abort(); reply->parent()->deleteLater();
    }
    if (trunkRig_) {
        trunkRig_->stop(); trunkRig_.reset();
        if (engine_ && engine_->nativeChannel(0)==trunkModule_) engine_->setNativeChannel(0,nullptr);
        trunkModule_.reset();
    }
    if (voiceEngine_) { voiceEngine_->stop(); voiceEngine_.reset(); }
    voiceExternal_=false;
    if(engine_ && trunkVoice_>=2) engine_->removeChannel(trunkVoice_);
    trunkVoice_=trunkControl_=-1; lastGrant_=voiceFrames_=0; voiceHz_=0; trunkStatus_.clear();
}
// The external receiver owns the control channel. Consume only its documented,
// receive-only SSE events. A local analog voice VFO can follow an MPT grant.
bool AppController::followExternalTrunk(const QString& protocol, const QString& system, int port, int group) {
    if (!receiveReady() || scanning_ || (protocol!="tetra" && protocol!="mpt1327") ||
        port<1 || port>65535 || group<0 || group>0xffffff || system.size()>128) return false;
    clearTrunk();
    auto* manager=new QNetworkAccessManager(this);
    manager->setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1/events").arg(port)));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Accept","text/event-stream");
    auto* reply=manager->get(request);
    reply->setReadBufferSize(131072);
    trunkControl_=activeVfo(); trunkEvents_=reply;
    trunkStatus_=uiText("正在连接本机集群事件流"); emit statsChanged();
    connect(reply,&QNetworkReply::metaDataChanged,this,[this,reply,protocol]{
        if (reply!=trunkEvents_) return;
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()!=200 ||
            !reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith("text/event-stream",Qt::CaseInsensitive)) {
            reply->abort(); return;
        }
        trunkStatus_=protocol.toUpper()+" · "+uiText("等待组呼授权"); emit statsChanged();
    });
    connect(reply,&QNetworkReply::readyRead,this,[this,reply,protocol,system,group,pending=QByteArray{},event=QByteArray{}]() mutable {
        if (reply!=trunkEvents_ || !engine_) return;
        pending+=reply->readAll();
        qsizetype cut;
        while ((cut=pending.indexOf('\n'))>=0) {
            const auto line=pending.first(cut).trimmed(); pending.remove(0,cut+1);
            if (line.startsWith("data:")) {event+=line.sliced(5).trimmed(); event+='\n';}
            if (event.size()>65536) {reply->abort();return;}
            if (!line.isEmpty() || event.isEmpty()) continue;
            const auto message=QJsonDocument::fromJson(std::exchange(event,{})).object();
            const auto kind=message["kind"].toString();
            auto grant=message["payload"].toObject();
            if (kind=="call.start" || kind=="call.end") grant=grant["grant"].toObject();
            else if (kind!="grant") continue;
            const int tg=grant["group_id"].toInt(-1);
            const auto hz=grant["frequency_hz"].toDouble();
            if (grant["protocol"].toString()!=protocol || (!system.isEmpty() && grant["system"].toString()!=system) ||
                tg<1 || tg>0xffffff || (group && tg!=group) || !validReceiveFrequency(hz) ||
                grant["individual"].toBool() || grant["data_call"].toBool()) continue;
            if (kind=="call.end" || grant["encrypted"].toBool()) {
                if (voiceHz_==hz && trunkGroup_==tg) {
                    if (trunkVoice_>=2) engine_->removeChannel(trunkVoice_);
                    trunkVoice_=-1; voiceHz_=0; trunkStatus_=protocol.toUpper()+" · "+uiText("等待组呼授权"); emit statsChanged();
                }
                continue;
            }
            if (trunkVoice_>=2 && (voiceHz_!=hz || trunkGroup_!=tg)) {engine_->removeChannel(trunkVoice_);trunkVoice_=-1;}
            voiceHz_=hz; trunkGroup_=tg; trunkEventClock_.restart();
            trunkStatus_=QString("%1 · TG %2 · %3").arg(protocol.toUpper()).arg(tg).arg(formatFrequency(hz));
            if (protocol=="mpt1327" && std::abs(hz-centerFrequency())+6250<sampleRate()*.5) {
                int id=trunkVoice_>=2 ? trunkVoice_ : kMaxVfos-1;
                while (id>=2 && (config_.hasVfo(id) || burstChannels_.contains(id))) --id;
                if (id>=2) {
                    auto p=demodParamsFromConfig(); p.mode=DemodMode::Nfm; p.offsetHz=hz-centerFrequency();
                    p.tunedHz=hz; p.bandwidthHz=12500; p.ifSettings={}; p.subtone={}; p.squelchEnabled=false;
                    if (engine_->setChannelParams(id,p)) {engine_->enableChannel(id,true); trunkVoice_=id; trunkStatus_+=" · VFO "+QString(QChar('A'+id));}
                }
            }
            emit statsChanged();
        }
        if (pending.size()>65536) reply->abort();
    });
    connect(reply,&QNetworkReply::finished,this,[this,reply]{
        if (reply!=trunkEvents_) return;
        const auto reason=reply->error()==QNetworkReply::NoError ? uiText("集群事件流已关闭") : reply->errorString();
        clearTrunk(); trunkStatus_=reason; emit statsChanged();
    });
    return true;
}
bool AppController::followTrunkSystem(const QString& system,int group,const QUrl& channelMap) {
    if (followingP25()) clearTrunk();
    if (!receiveReady() || scanning_ || activeVfo()!=0 || group<0 || group>65535 || engine_->nativeChannel(0)) return false;
    const auto mode=system=="P25" ? radio::StreamMode::TrunkP25 : system=="DMR" ? radio::StreamMode::TrunkDmr :
        system=="NXDN48" ? radio::StreamMode::TrunkNxdn48 : radio::StreamMode::TrunkNxdn96;
    if ((system!="NXDN96" && mode==radio::StreamMode::TrunkNxdn96) || !radio::StreamDecoder::available(mode)) return false;
    radio::TrunkOptions options; options.group=group;
    if (!channelMap.isEmpty()) {
        QFileInfo file(channelMap.toLocalFile());
        if (!channelMap.isLocalFile() || !file.isReadable() || !file.isFile() || file.size()>8*1024*1024) return false;
        options.channelMap=file.absoluteFilePath().toStdString();
    }
    RigReceiver rig=rigReceiver();
    rig.active=[] {return 0;}; rig.select=[](int id){return id==0;}; rig.frequency=[this]{return qRound64(tunedFrequency());};
    rig.tune=[this](qint64 hz){return trunkModule_ && !scanning_ && tuneTo(double(hz));};
    rig.mode=[] {return QByteArray("FM");}; rig.width=[this]{return qRound(bandwidthHz());}; rig.setMode=[](QByteArray,int){return false;};
    auto control=std::make_unique<RigControl>(std::move(rig),[]{});
    if (!control->listen(0)) return false;
    options.rigPort=control->port();
    auto decoder=std::make_shared<radio::NativeChannel>(radio::RxKind::Trunk);
    decoder->configureTrunk(mode,options);
    if (!applyActivePreset(tunedFrequency(),"RAW",mode==radio::StreamMode::TrunkNxdn48 ? 7000 : 12500) || !engine_->setNativeChannel(0,decoder)) return false;
    trunkHome_=tunedFrequency(); trunkControl_=0; trunkRig_=std::move(control); trunkModule_=std::move(decoder);
    trunkStatus_=system+" · DSD-FME"; emit statsChanged(); return true;
}
bool AppController::followP25(bool enabled,int group,const QString& voiceDevice,int rate) {
    const double home = trunkRig_ ? trunkHome_ : 0;
    clearTrunk();
    if (!enabled && home && receiveReady() && !scanning_) tuneTo(home);
    if(!enabled) {emit statsChanged();return true;}
    if(!receiveReady() || scanning_ || group<0 || group>65535 || !radio::rxAvailable(radio::RxKind::P25p1)) return false;
    std::unique_ptr<ReceiverEngine> second;
    if (!voiceDevice.trimmed().isEmpty()) {
        if (voiceDevice.trimmed().toStdString()==config_.source.device_args || rate<48000 || rate>10000000) return false;
        SoapySourceSettings s; s.deviceArgs=voiceDevice.trimmed().toStdString(); s.sampleRate=rate; s.centerFrequency=activeFrequency();
        DemodParams p; p.mode=DemodMode::Raw; p.tunedHz=s.centerFrequency; p.offsetHz=0; p.bandwidthHz=12500; p.squelchEnabled=false; p.volume=0;
        try {
            second=std::make_unique<ReceiverEngine>(std::make_unique<SoapySource>(s),SpectrumConfig{},p,nullptr);
            second->setAudioDevice(config_.audio.output_id); second->start(enableAudio_);
            if (!second->running()) { emit errorOccurred(QString::fromStdString(second->lastError())); return false; }
        } catch(const std::exception& e) {emit errorOccurred(QString::fromUtf8(e.what())); return false;}
    }
    const auto id=activeVfo(); auto m=engine_->nativeChannel(id);
    if(!m) {if(!mountReceiver("p25cc",false,45.45,170,false,{})) return false;m=engine_->nativeChannel(id);}
    if(!m || m->kind!=radio::RxKind::P25cc) {emit errorOccurred(uiText("请选择空闲或已挂载 P25 控制信道的 VFO"));return false;}
    voiceEngine_=std::move(second);
    trunkControl_=id;trunkCenter_=centerFrequency();trunkGroup_=group;lastGrant_=m->reading().grantSequence;
    trunkStatus_=uiText("等待组呼授权");emit statsChanged();return true;
}
void AppController::pollTrunk() {
    if (trunkEvents_) {
        if (!engine_ || !engine_->running() || scanning_) { clearTrunk(); return; }
        if (trunkVoice_>=2 && trunkEventClock_.elapsed()>120000) {
            engine_->removeChannel(trunkVoice_); trunkVoice_=-1; voiceHz_=0;
        }
        return;
    }
    if (trunkRig_) {
        if (!engine_ || !engine_->running() || scanning_ || engine_->nativeChannel(0)!=trunkModule_) { clearTrunk(); return; }
        const auto r=trunkModule_->reading(); trunkStatus_=QString("DSD-FME · %1 · %2").arg(formatFrequency(tunedFrequency()),QString::fromStdString(r.status));
        return;
    }
    auto m=engine_?engine_->nativeChannel(trunkControl_):nullptr;
    if(!m || m->kind!=radio::RxKind::P25cc || !engine_->running() || scanning_ || trunkCenter_!=centerFrequency()) {clearTrunk(); return;}
    if (voiceExternal_ && voiceEngine_) {
        auto p=voiceEngine_->demodParams(); const double level=muted() ? 0. : volume();
        if (p.volume!=level) { p.volume=level; voiceEngine_->setDemodParams(p); }
        if (!voiceEngine_->running()) {clearTrunk();return;}
        if (auto module=voiceEngine_->nativeChannel(0)) { auto frames=module->reading().frames; if (frames!=voiceFrames_) {voiceFrames_=frames; grantAge_.restart();} }
        if (grantAge_.elapsed()>5000) {auto p=voiceEngine_->demodParams(); p.volume=0; voiceEngine_->setDemodParams(p);voiceEngine_->setNativeChannel(0,nullptr);voiceExternal_=false;voiceHz_=0;voiceFrames_=0;}
    }
    if(trunkVoice_>=2) {
        if(auto voice=engine_->nativeChannel(trunkVoice_)) {auto f=voice->reading().frames;if(f!=voiceFrames_){voiceFrames_=f; grantAge_.restart();}}
        if(grantAge_.elapsed()>5000) {engine_->removeChannel(trunkVoice_);trunkVoice_=-1;voiceHz_=0;voiceFrames_=0;trunkStatus_=uiText("等待组呼授权");}
    }
    const auto r=m->reading(); if(r.grantSequence==lastGrant_) return; lastGrant_=r.grantSequence;
    auto g=r.grant;if(!g.group || (trunkGroup_ && g.group!=unsigned(trunkGroup_))) return;
    if (voiceEngine_) {
        if (!voiceExternal_ || voiceHz_!=g.hz) {
            if (!voiceEngine_->setCenterFrequency(g.hz)) {trunkStatus_=uiText("第二接收机重调失败");return;}
            auto p=voiceEngine_->demodParams(); p.tunedHz=g.hz; p.offsetHz=g.hz-voiceEngine_->sourceInfo().centerFrequency;
            voiceEngine_->setDemodParams(p); voiceEngine_->setNativeChannel(0,std::make_shared<radio::NativeChannel>(radio::RxKind::P25p1));
            voiceExternal_=true; voiceHz_=g.hz; voiceFrames_=0;
        }
        auto voiceParams=voiceEngine_->demodParams(); voiceParams.volume=muted() ? 0. : volume(); voiceEngine_->setDemodParams(voiceParams); grantAge_.restart();
        trunkStatus_=QString("TG %1 · RX2 · %2").arg(g.group).arg(formatFrequency(g.hz)); return;
    }
    if(std::abs(g.hz-centerFrequency())+6250>=sampleRate()/2) {trunkStatus_=uiText("授权超出当前采样窗口");return;}
    if(trunkVoice_>=2 && voiceHz_==g.hz) {grantAge_.restart();return;}
    int id=trunkVoice_; if(id<0) {id=kMaxVfos-1;while(id>=2 && (config_.hasVfo(id)||burstChannels_.contains(id))) --id;}
    if(id<2) {trunkStatus_=uiText("没有空闲语音 VFO");return;}
    auto p=demodParamsFromConfig();p.mode=DemodMode::Raw;p.offsetHz=g.hz-centerFrequency();p.tunedHz=g.hz;p.bandwidthHz=12500;p.ifSettings={};p.volume=1;p.squelchEnabled=false;
    if(!engine_->setChannelParams(id,p)) return;
    engine_->enableChannel(id,true);engine_->setNativeChannel(id,std::make_shared<radio::NativeChannel>(radio::RxKind::P25p1));
    voiceHz_=g.hz;trunkVoice_=id;voiceFrames_=0;grantAge_.start();trunkStatus_=QString("TG %1 · VFO %2 · %3").arg(g.group).arg(QChar('A'+id)).arg(formatFrequency(g.hz));
}
}
