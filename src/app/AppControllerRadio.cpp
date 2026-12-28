#include "app/UiText.h"
#include "app/AdifLog.h"
#include "app/AppController.h"
#include "app/GeoService.h"
#include <QTimeZone>
#include "app/AppControllerUtils.h"
#include "radio/Navigation.h"
#include "radio/Rotator.h"
#include "radio/ShuttleDial.h"
#include "radio/AprsNetwork.h"
#include "app/StationInstruments.h"
#include "audio/VstEffect.h"
#include "radio/PacketTrial.h"
#include <QDateTime>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QQuickWindow>
#include "ui/SpectrumItem.h"
#include <QDir>
#include <QImage>
#include <QBuffer>
#include <QImageReader>
#include <QUuid>
#include <QRegularExpression>
#include <QtConcurrentRun>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <sys/stat.h>
#endif

namespace sdrx {
using namespace controller_detail;
// An authorization owns the exact channels displayed at confirmation. File
// references are checked again before use and held read-only during Windows TX.
struct AppController::RemotePttGrant {
    struct Input {
        std::filesystem::path path;
        std::uint64_t device=0, id=0, size=0, modified=0, changed=0;
        bool operator==(const Input&) const = default;
    };
    QVariantMap options;
    std::vector<radio::TxChannel> channels;
    std::vector<Input> files;
    std::vector<std::shared_ptr<void>> locks;
    QString source, paddle;
    qint64 expiresUtc=0;
    bool inspect(bool first, bool lockInputs) {
        std::vector<Input> current;
        std::string mic;
        for (auto& channel : channels) {
            if (channel.microphone) {
                if (mic.empty()) mic=radio::defaultTxMicrophoneKey();
                if (mic.empty() || (!first && channel.microphoneKey!=mic)) return false;
                channel.microphoneKey=mic;
            }
            if (channel.input.empty()) continue;
            std::error_code ec;
            Input input;
            input.path=std::filesystem::canonical(channel.input,ec);
            if (ec || !std::filesystem::is_regular_file(input.path,ec)) return false;
#ifdef Q_OS_WIN
            HANDLE h=CreateFileW(input.path.c_str(),GENERIC_READ,
                lockInputs ? FILE_SHARE_READ : FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            if (h==INVALID_HANDLE_VALUE) return false;
            std::shared_ptr<void> handle(h,[](void* file){CloseHandle(file);});
            BY_HANDLE_FILE_INFORMATION info{};
            FILE_BASIC_INFO basic{};
            if (!GetFileInformationByHandle(h,&info) ||
                !GetFileInformationByHandleEx(h,FileBasicInfo,&basic,sizeof(basic))) return false;
            input.changed=std::uint64_t(basic.ChangeTime.QuadPart);
            input.device=info.dwVolumeSerialNumber;
            input.id=(std::uint64_t(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
            input.size=(std::uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
            input.modified=(std::uint64_t(info.ftLastWriteTime.dwHighDateTime)<<32)|info.ftLastWriteTime.dwLowDateTime;
            if (lockInputs) locks.push_back(std::move(handle));
#else
            struct stat info{};
            if (::stat(input.path.c_str(),&info)!=0) return false;
            input.device=info.st_dev; input.id=info.st_ino; input.size=info.st_size; input.changed=info.st_ctime;
            input.modified=std::filesystem::last_write_time(input.path,ec).time_since_epoch().count();
            if (ec) return false;
#endif
            if (lockInputs) channel.input=input.path;
            current.push_back(std::move(input));
        }
        if (first) files=std::move(current);
        return first || current==files;
    }
};
QObject* AppController::rotator() const { return rotator_.get(); }
QObject* AppController::aprsNetwork() const { return aprsNetwork_; }
QObject* AppController::shuttle() const { return shuttle_; }
QObject* AppController::instruments() const { return instruments_; }
bool AppController::eventFilter(QObject* watched,QEvent* event) {
    // The transmitter controls can live in this receiver's separate settings
    // window. Never route a key from the analyzer or a different receiver.
    if (!txBusy_ || (watched!=workbenchWindow_ && (!spectrumItem_ || watched!=spectrumItem_->window()))) return false;
    if (event->type()==QEvent::WindowDeactivate) { releasePtt(); return false; }
    if (event->type()!=QEvent::KeyPress && event->type()!=QEvent::KeyRelease) return false;
    auto* key=static_cast<QKeyEvent*>(event);
    if (key->key()!=Qt::Key_K || std::none_of(txChannels_.begin(),txChannels_.end(),[](const auto& c){return bool(c.straightKey);})) return false;
    if (!key->isAutoRepeat()) setCwKey(event->type()==QEvent::KeyPress);
    return true;
}
bool AppController::connectPaddle(const QString& port) {
    if (txBusy_) return false;
    invalidatePtt();
    paddleTimer_.stop(); paddlePort_.close(); paddleName_.clear(); paddleContacts_->store(0);
    QString error;
    if (!port.isEmpty() && paddlePort_.open(port,9600,error)) { paddleName_=port; paddleTimer_.start(); }
    if (!error.isEmpty()) emit errorOccurred(error);
    emit txChanged(); return error.isEmpty();
}
void AppController::initializeWorkbench() {
    connect(&remotePttTimer_,&QTimer::timeout,this,[this]{ checkRemotePtt(false); });
    paddleTimer_.setTimerType(Qt::PreciseTimer); paddleTimer_.setInterval(5);
    connect(&paddleTimer_, &QTimer::timeout, this,[this]{
        const int contacts=paddlePort_.paddleContacts();
        if (contacts>=0) { paddleContacts_->store(txBusy_ ? unsigned(contacts) : 0u); return; }
        paddleContacts_->store(0); paddleTimer_.stop(); paddlePort_.close(); paddleName_.clear();
        if (std::any_of(txChannels_.begin(),txChannels_.end(),[](const auto& ch){return bool(ch.paddle);})) stopTransmitter();
        emit errorOccurred(uiText("USB 电键已断开")); emit txChanged();
    });
    aprsNetwork_=new radio::AprsNetwork;
    aprsNetwork_->setParent(this);
    instruments_ = new StationInstruments;
    instruments_->setParent(this);
    shuttle_ = new ShuttleDial;
    shuttle_->setParent(this);
    connect(shuttle_, &ShuttleDial::tuned, this, [this](int steps){ nudgeTuning(steps*frequencyStep()); });
    connect(shuttle_, &ShuttleDial::muteToggled, this, [this]{ setMuted(!muted()); });
    rotator_ = std::make_unique<radio::Rotator>();
    rotator_->setParent(this);
    connect(&trialJob_, &QFutureWatcher<QVariantMap>::finished, this, [this] {
        trialState_ = trialJob_.result();
        emit packetTrialChanged();
    });
    passTimer_.setInterval(1000);
    connect(&passTimer_, &QTimer::timeout, this, &AppController::updatePassTracking);
    if (auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        gui->installEventFilter(this);
        connect(gui, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive) releasePtt();
        });
        connect(gui, &QCoreApplication::aboutToQuit, this, &AppController::releasePtt);
    }
    connect(&txJob_, &QFutureWatcher<QString>::finished, this, [this] {
        const QString error = txJob_.result();
        const bool hardware = ptt_ != Ptt::Idle;
        ptt_ = Ptt::Idle;
        txBusy_ = false;
        if (!error.isEmpty()) txStatus_ = error;
        else if (hardware) txStatus_ = uiText("PTT 已到时限，已停发");
        else if (pendingTxFile_.isEmpty()) txStatus_ = uiText("输出完成");
        else { lastTxFile_ = pendingTxFile_; txStatus_ = uiText("已保存 %1").arg(lastTxFile_); }
        emit txChanged();
    });
}
QVariantMap AppController::aircraftLook(double siteLat,double siteLon,double lat,double lon,double altitudeFt) const {
    return radio::terrestrialLook(siteLat,siteLon,lat,lon,altitudeFt*.3048);
}
QVariantMap AppController::observeSky(const QString& target,double lat,double lon,double ra,double dec) const {
    return radio::skyPosition(target,lat,lon,ra,dec,QDateTime::currentDateTimeUtc());
}
QVariantMap AppController::sampleMapOrbit(double siteLat,double siteLon) const {
    // Published SGP4 verification orbit, evaluated at its historical epoch.
    const QString tle=QStringLiteral("Vanguard 1\n1 00005U 58002B   00179.78495062  .00000023  00000-0  28098-4 0  4753\n2 00005  34.2682 348.7242 1859667 331.7664  19.3264 10.82419157413667");
    const auto epoch=QDateTime::fromString(QStringLiteral("2000-06-27T18:50:19Z"),Qt::ISODate);
    auto sample=radio::satellitePosition(tle,siteLat,siteLon,100e6,epoch,true);
    if (!sample.contains("error")) sample.insert("utc",epoch.toMSecsSinceEpoch());
    return sample;
}
QVariantMap AppController::observeSatellite(const QString& tle,double lat,double lon,double hz,bool forecast) const {
    return radio::satellitePosition(tle,lat,lon,hz,QDateTime::currentDateTimeUtc(),forecast);
}
void AppController::setEffectRoute(int id) {
    if (id < -1 || id >= kMaxVfos || (id >= 0 && !config_.hasVfo(id)) || effectRoute_ == id) return;
    effectRoute_ = id; emit audioEffectChanged();
}
void AppController::clearChannelEffect(int id) {
    if (engine_) engine_->setAudioEffect({}, id);
    audioEffects_[id + 1].reset(); effectPaths_[id + 1].clear();
    if (effectRoute_ == id) effectRoute_ = -1;
    emit audioEffectChanged();
}
QVariantMap AppController::audioEffect() const {
    if (!audioEffects_[effectRoute_ + 1]) return {};
    return {{"name",audioEffects_[effectRoute_ + 1]->name()},{"parameters",audioEffects_[effectRoute_ + 1]->parameters()},{"bypassed",audioEffects_[effectRoute_ + 1]->bypassed()}};
}
bool AppController::loadAudioEffect(const QUrl& url) {
    if (!url.isLocalFile()) return false;
    QString error;
    auto effect = VstEffect::load(fsPath(url.toLocalFile()),error);
    if (!effect) { emit errorOccurred(error); return false; }
    if (engine_) engine_->setAudioEffect(effect, effectRoute_);
    effectPaths_[effectRoute_ + 1] = url.toLocalFile();
    audioEffects_[effectRoute_ + 1]=std::move(effect);
    emit audioEffectChanged();
    return true;
}
void AppController::bypassAudioEffect(bool enabled) {
    if (audioEffects_[effectRoute_ + 1]) { audioEffects_[effectRoute_ + 1]->setBypassed(enabled); emit audioEffectChanged(); }
}
void AppController::unloadAudioEffect() {
    if (engine_) engine_->setAudioEffect({}, effectRoute_);
    effectPaths_[effectRoute_ + 1].clear();
    audioEffects_[effectRoute_ + 1].reset();
    emit audioEffectChanged();
}
bool AppController::setEffectParameter(int index, double value) {
    return audioEffects_[effectRoute_ + 1] && audioEffects_[effectRoute_ + 1]->setParameter(index,value);
}
bool AppController::startPacketTrial(int count, double snr, int seed) {
    if (trialState_.value("busy").toBool() || count < 1 || count > 128 || !(snr >= -30 && snr <= 60)) return false;
    trialState_ = {{"busy",true}};
    trialCancel_ = false;
    trialJob_.setFuture(QtConcurrent::run([count,snr,seed,cancel=&trialCancel_]() -> QVariantMap {
        try {
            const auto result = radio::measurePacketErrors(count, snr, seed, *cancel);
            return {{"sent",result.sent},{"received",result.received},{"snr",snr},{"cancelled",result.sent<count}};
        } catch (const std::exception& e) { return {{"error",QString::fromUtf8(e.what())}}; }
    }));
    emit packetTrialChanged();
    return true;
}
QVariantMap AppController::passTracking() const {
    return {{"active", pass_.has_value()}, {"status", passStatus_}, {"nominal", pass_ ? pass_->nominal : 0.}};
}
bool AppController::startPassTracking(const QString& tle, double lat, double lon, double nominal, int bookmark) {
    if (!engine_ || scanning_ || bookmark < -1 || bookmark >= int(config_.bookmarks.size())) {
        emit errorOccurred(uiText("请先选择接收源和有效预设，并停止扫描"));
        return false;
    }
    std::optional<Bookmark> preset;
    if (bookmark >= 0) {
        preset = config_.bookmarks[bookmark];
        nominal = preset->targetFrequency();
    }
    const auto state = observeSatellite(tle, lat, lon, nominal, false);
    if (state.contains("error")) { emit errorOccurred(state.value("error").toString()); return false; }
    pass_ = TrackedPass{tle, lat, lon, nominal, activeVfo(), std::move(preset), {}};
    passTimer_.start();
    updatePassTracking();
    return pass_.has_value();
}
void AppController::endPassTracking(const QString& status) {
    passTimer_.stop();
    pass_.reset();
    passStatus_ = status;
    emit passTrackingChanged();
}
void AppController::stopPassTracking() { endPassTracking(uiText("过境调谐已停止")); }
void AppController::updatePassTracking() {
    if (!pass_) return;
    if (!engine_ || scanning_ || activeVfo() != pass_->vfo) { stopPassTracking(); return; }
    const auto position = observeSatellite(pass_->tle, pass_->lat, pass_->lon, pass_->nominal, false);
    if (position.contains("error")) { endPassTracking(position.value("error").toString()); return; }
    const double elevation = position.value("el").toDouble();
    const auto action = pass_->tuning.update(pass_->nominal, elevation, position.value("doppler").toDouble());
    if (action) {
        const bool preset = action->acquire && pass_->preset.has_value();
        const bool ok = preset ? applyActivePreset(action->frequency, pass_->preset->mode, pass_->preset->bandwidth) : tuneActive(action->frequency);
        if (!ok) { endPassTracking(uiText("接收窗口无法使用过境频率，已停止跟踪")); return; }
    }
    if (!pass_) return;
    passStatus_ = elevation > 0 ? uiText("过境中 · VFO %1 · %2 Hz").arg(qstr(vfoName(pass_->vfo))).arg(qRound64(activeFrequency()))
                                : uiText("等待过境 · VFO %1").arg(qstr(vfoName(pass_->vfo)));
    emit passTrackingChanged();
}
QVariantList AppController::rxModules() const {
    QVariantList list;
    for (auto& m : radio::rxModules) if (radio::rxAvailable(m.kind)) list.append(QVariantMap{{"key",m.id},{"label",uiText(m.label)},{"minRate",m.minimumRate},{"width",m.bandwidth}});
    return list;
}
QVariantList AppController::txModules() const {
    QVariantList list;
    for (const auto& m : radio::txModules) {
        using radio::TxMode;
        bool available = true;
        switch (m.mode) {
        case TxMode::Dv1600: case TxMode::Dv700: available=radio::FreeDv::available(); break;
        case TxMode::Angel61: available=radio::AngelVoice::available(); break;
        case TxMode::M17: available=radio::M17Modem::available(); break;
        case TxMode::Drm: available=radio::DrmWriter::available(); break;
        case TxMode::DvbS2: available=radio::DvbTransport::available(true,true); break;
        case TxMode::DvbS: available=radio::DvbTransport::available(true); break;
        case TxMode::DvbT: case TxMode::DvbT2: available=radio::terrestrialAvailable(); break;
        case TxMode::DabEnsemble: available=radio::etiAvailable(); break;
        default: break;
        }
        if (available) list.append(QVariantMap{{"key",m.id},{"label",uiText(m.label)}});
    }
    return list;
}
QVariantList AppController::radioChannels() const {
    QVariantList rows;
    if (!engine_) return rows;
    for (int id=0;id<kMaxVfos;++id) if (auto instance=engine_->nativeChannel(id)) {
        auto r=instance->reading(); QVariantList targets;
        auto m=std::find_if(std::begin(radio::rxModules),std::end(radio::rxModules),[&](auto& x){return x.kind==instance->kind;});
        // The trunk follower is mounted by followTrunkSystem, never directly
        // from the list of user-selectable receivers.
        if (m == std::end(radio::rxModules)) {
            static constexpr radio::RxModule trunk{radio::RxKind::Trunk, "trunk", "DSD-FME", 0, 0};
            if (instance->kind != trunk.kind) continue;
            m = &trunk;
        }
        const auto now = QDateTime::currentMSecsSinceEpoch();
        for (const auto& t : r.targets) {
            if (now - t.receivedMs > 900000) continue;
            QVariantList trail;
            for (const auto& fix : t.trail) {
                QVariantMap point{{"lat",fix.latitude},{"lon",fix.longitude}};
                if (fix.altitudeFt) point.insert("altKm",*fix.altitudeFt * .0003048);
                trail.append(point);
            }
            QVariantMap target{{"id",qstr(t.station)}, {"uid",QString::number(id)+"/"+m->id+"/"+qstr(t.station)},
                {"kind",m->id},{"hz",r.frequency},{"vfo",id},{"dbfs",t.dbfs}, {"source","VFO "+qstr(vfoName(id))}, {"detail",qstr(t.text)},
                {"lat",*t.latitude}, {"lon",*t.longitude}, {"trail",trail}, {"time",t.receivedMs}};
            const auto& info = t.traffic;
            if (!info.call.empty()) target.insert("call",qstr(info.call));
            if (info.shipType) target.insert("shipType",*info.shipType);
            if (info.altitudeFt) target.insert("altFt",*info.altitudeFt);
            if (info.speedKt) target.insert("speedKt",*info.speedKt);
            if (info.course) target.insert("course",*info.course);
            if (info.climbFpm) target.insert("climbFpm",*info.climbFpm);
            if (t.radial) target.insert("bearing",*t.radial);
            targets.append(target);
        }
        QVariantList heard;
        for (auto it=r.heard.rbegin();it!=r.heard.rend();++it) heard.append(QVariantMap{{"text",qstr(it->text)},{"hz",it->hz},
            {"utc",it->captureUtcMs ? QDateTime::fromMSecsSinceEpoch(*it->captureUtcMs,QTimeZone::UTC).toString(Qt::ISODateWithMs) : QString{}},
            {"estimated",it->estimated},{"relativeMs",it->relativeMs},
            {"deviceTimeNs",it->deviceTimeNs ? QString::number(*it->deviceTimeNs) : QString{}},
            {"decodedUtc",QDateTime::fromMSecsSinceEpoch(it->decodedUtcMs,QTimeZone::UTC).toString(Qt::ISODateWithMs)}});
        rows.append(QVariantMap{{"heard",heard},{"id",id},{"name",qstr(vfoName(id))},{"key",m->id},{"label",uiText(m->label)},
            {"file",QUrl::fromLocalFile(QString::fromStdU16String(instance->outputPath().u16string()))},{"frequency",r.frequency},{"rate",r.rate},{"samples",double(r.samples)},{"frames",double(r.frames)},
            {"rejected",r.rejected ? QVariant(double(*r.rejected)) : QVariant{}},
            {"speechDelayMs",r.speechDelayMs},{"expiredSpeechFrames",double(r.expiredSpeechFrames)},
            {"captureUtc",r.captureUtcMs ? QDateTime::fromMSecsSinceEpoch(*r.captureUtcMs,QTimeZone::UTC).toString(Qt::ISODateWithMs) : QString{}},
            {"deviceTimeNs",r.deviceTimeNs ? QString::number(*r.deviceTimeNs) : QString{}},{"estimatedUtc",r.estimatedUtc},
            {"text",qstr(r.text)},{"status",uiText(r.status.c_str())},{"targets",targets},{"drift",r.offset}});
    }
    return rows;
}
bool AppController::mountReceiver(const QString& key,bool newChannel,double baud,double shift,bool reverse,const QVariantMap& beacon) {
    auto m=std::find_if(std::begin(radio::rxModules),std::end(radio::rxModules),[&](auto& v){return key==v.id;});
    if (!engine_ || m==std::end(radio::rxModules)) { emit errorOccurred(uiText("请先选择可用的接收源")); return false; }
    if (!radio::rxAvailable(m->kind)) { emit errorOccurred(uiText("所选信道的解码器不可用")); return false; }
    if (m->kind==radio::RxKind::P25p2) {
        const auto network=beacon.value("service").toString().trimmed();
        static const QRegularExpression format("^[0-9a-fA-F]{11}$");
        if (!network.isEmpty() && !format.match(network).hasMatch()) {
            emit errorOccurred(uiText("P25 系统参数需要 5 位 WACN、3 位 SYSID、3 位 NAC（十六进制）"));return false;
        }
    }
    const bool observation=m->kind==radio::RxKind::Hydrogen || m->kind==radio::RxKind::Solar || m->kind==radio::RxKind::Sid;
    const double seconds=beacon.value("integration",5).toDouble();
    if (observation && !(seconds>=.1 && seconds<=120)) { emit errorOccurred(uiText("观测积分范围为 0.1–120 秒")); return false; }
    const bool satelliteTv=m->kind==radio::RxKind::DvbS || m->kind==radio::RxKind::DvbS2;
    const int symbols=beacon.value("symbols",250000).toInt();
    if (satelliteTv && (symbols<32000 || symbols>2000000)) {
        emit errorOccurred(uiText("卫星电视支持 32 k–2 MBd")); return false;
    }
    const bool terrestrial = m->kind==radio::RxKind::DvbT || m->kind==radio::RxKind::DvbT2;
    const auto tvKhz = beacon.value("tvKhz",8000).toInt();
    if (terrestrial && !radio::terrestrialWidth(m->kind==radio::RxKind::DvbT2,tvKhz)) {
        emit errorOccurred(uiText("不支持此电视频道带宽")); return false;
    }
    const bool lora=m->kind==radio::RxKind::Lora;
    const radio::ChirpSettings chirp{beacon.value("sf",7).toInt(),beacon.value("bw",125000).toInt(),
        beacon.value("cr",1).toInt()};
    if (lora && !chirp.valid()) {emit errorOccurred(uiText("不支持此 LoRa 参数组合"));return false;}
    std::optional<std::pair<double,double>> surface;
    if (m->kind==radio::RxKind::Aircraft && !beacon.isEmpty()) {
        bool a=false,b=false;
        const double lat=beacon.value("lat").toDouble(&a),lon=beacon.value("lon").toDouble(&b);
        if (!a || !b || !(std::abs(lat)<=90 && std::abs(lon)<=180)) {
            emit errorOccurred(uiText("请同时填写有效的参考纬度和经度"));return false;
        }
        surface={{lat,lon}};
    }
    const double required=lora ? 192000.*(chirp.bandwidth/125000) :
        terrestrial ? tvKhz*1250. : satelliteTv ? 2.*symbols : m->minimumRate;
    if (sampleRatePending() || sampleRate()<required) { emit errorOccurred(uiText("此模块至少需要 %1 Sa/s 的有效输入").arg(required)); return false; }
    if (m->kind==radio::RxKind::Rtty) {
        if (!(baud>=30 && baud<=300) || !(shift>=50 && shift<=1000)) { emit errorOccurred(uiText("RTTY 支持 30–300 Bd、50–1000 Hz 频移")); return false; }
    } else { baud=45.45; shift=170; reverse=false; }
    std::optional<radio::VorSite> site;
    if (m->kind==radio::RxKind::Vor && !beacon.isEmpty()) {
        bool latOk=false,lonOk=false,decOk=false;
        const double lat=beacon.value("lat").toDouble(&latOk), lon=beacon.value("lon").toDouble(&lonOk);
        const double dec=beacon.value("declination").toDouble(&decOk);
        if (!latOk || !lonOk || !decOk || !(std::abs(lat)<=90 && std::abs(lon)<=180 && std::abs(dec)<=180)) {
            emit errorOccurred(uiText("请检查 VOR 台站坐标与磁差")); return false;
        }
        site=radio::VorSite{beacon.value("name").toString().trimmed().left(32).toStdString(),lat,lon,dec};
        if (site->name.empty()) site->name="VOR";
    }
    auto frequency=activeFrequency(); auto old=activeVfo();
    auto width=m->bandwidth>0 ? m->bandwidth : activeBandwidth();
    if (lora) width=145000.*(chirp.bandwidth/125000);
    if (terrestrial) width=tvKhz*1000.;
    if (satelliteTv) width=symbols*1.4;
    if (m->kind==radio::RxKind::Rtty) width=std::max(width,shift+4*baud);
    const auto mode=m->bandwidth>0 ? std::string("RAW") : activeModeName().toStdString();
    if (m->kind==radio::RxKind::Afc && mode.starts_with("X-")) {
        emit errorOccurred(uiText("AFC 仅支持内置解调模式，请先切换模式")); return false;
    }
    const auto [lo,hi]=tuningRange(sampleRate(),width,mode);
    if (frequency-centerFrequency()<lo || frequency-centerFrequency()>hi) { emit errorOccurred(uiText("完整的接收通带须位于当前采样窗口内")); return false; }
    QString file;
    if (m->kind==radio::RxKind::File || terrestrial || satelliteTv || observation) {
        if (!QDir().mkpath(recordingDirectory())) { emit errorOccurred(uiText("无法创建 I/Q 录制目录")); return false; }
        if (observation) file=QDir(recordingDirectory()).filePath(key+"_"+QUuid::createUuid().toString(QUuid::Id128)+".csv");
        else file=(terrestrial || satelliteTv) ? QDir(recordingDirectory()).filePath("tv_"+QUuid::createUuid().toString(QUuid::Id128)+".ts") : recordingFilePath("channel_iq",frequency);
    }
    if (!newChannel && engine_->nativeChannel(old)) { emit errorOccurred(uiText("当前 VFO 已挂载模块，请先卸载或选择新 VFO")); return false; }
    int id=newChannel ? addVfo() : old;
    if (id<0) return false;
    auto module=std::make_shared<radio::NativeChannel>(m->kind,baud,shift,reverse,fsPath(file),site,
        beacon.value("service").toString().trimmed().left(64).toStdString(),symbols,tvKhz,seconds);
    if (lora) module->setChirp(chirp);
    if (surface) module->setSurfaceReference(surface->first,surface->second);
    if (!applyActivePreset(frequency,mode,width) || !engine_->setNativeChannel(id,module)) {
        if (newChannel) { removeVfo(id); setActiveVfo(old); }
        return false;
    }
    if (!file.isEmpty()) { recordingStatus_=file; emit recordingChanged(); }
    emit statsChanged(); return true;
}
void AppController::unmountReceiver(int id) {
    if(geo_) geo_->collect();
    if (engine_ && engine_->setNativeChannel(id,nullptr)) emit statsChanged();
}
bool AppController::logContact(const QString& station,const QString& call,const QString& band,const QString& mode,double hz,const QString& utc,bool swl) {
    const auto when=QDateTime::fromString(utc,Qt::ISODate);
    const auto record=utc.endsWith('Z') ? adifRecord(station,call,band,mode,hz,when,swl) : QByteArray{};
    const auto path=QDir(recordingDirectory()).filePath("contacts.adi"); QString error;
    if (!QDir().mkpath(recordingDirectory()) || !appendAdif(path,record,error)) {
        emit errorOccurred(error.isEmpty() ? uiText("无法创建录制目录") : uiText(error.toStdString().c_str())); return false;
    }
    recordingStatus_=path; emit recordingChanged(); return true;
}
bool AppController::saveAptImage(int id,const QUrl& path) {
    auto m=engine_ ? engine_->nativeChannel(id) : nullptr;
    if (!m || !path.isLocalFile()) return false;
    if (m->kind==radio::RxKind::Apt) {
        if (aptSnapshot(id).save(path.toLocalFile(),"PNG")) return true;
        emit errorOccurred(uiText("尚无同步扫描行，或图片写入失败")); return false;
    }
    int rows=0,width=0; auto bytes=m->image(rows,&width);
    if (rows && QImage(bytes.data(),width,rows,width,QImage::Format_Grayscale8).save(path.toLocalFile(),"PNG")) return true;
    emit errorOccurred(uiText("尚无同步扫描行，或图片写入失败")); return false;
}
QVariantMap AppController::matchAptTle(const QUrl& file, unsigned norad, const QString& utc) const {
    QFile input(file.toLocalFile());
    if (!file.isLocalFile() || !input.open(QIODevice::ReadOnly) || input.size() > 8*1024*1024) return {{"error",uiText("请选择 8 MiB 以内的本地 TLE 文件")}};
    return radio::matchTleEpoch(QString::fromLatin1(input.readAll()),norad,QDateTime::fromString(utc.trimmed(),Qt::ISODateWithMs));
}
QString AppController::aptTimeEstimate(int id) const {
    return aptSnapshot(id).text("sdrx:first_line_utc");
}
QImage AppController::aptSnapshot(int id) const {
    const auto module = engine_ ? engine_->nativeChannel(id) : nullptr;
    if (!module || module->kind!=radio::RxKind::Apt) return {};
    int rows=0, width=0;
    std::int64_t firstMs=0;
    const auto bytes = module->image(rows,&width,&firstMs);
    if (!rows) return {};
    auto image = QImage(bytes.data(),width,rows,width,QImage::Format_Grayscale8).copy();
    if (firstMs>0) image.setText("sdrx:first_line_utc", QDateTime::fromMSecsSinceEpoch(firstMs,QTimeZone::UTC).toString(Qt::ISODateWithMs));
    return image;
}
QString AppController::radioPicture(int id) const {
    auto module=engine_ ? engine_->nativeChannel(id) : nullptr;
    if (!module) return {};
    int rows=0,width=0;
    const auto pixels=module->image(rows,&width);
    if (rows<=0 || width<=0) return {};
    QImage field(pixels.data(),width,rows,width,QImage::Format_Grayscale8);
    QByteArray png;
    QBuffer output(&png);
    if (!output.open(QIODevice::WriteOnly) || !field.save(&output,"PNG")) return {};
    return "data:image/png;base64,"+QString::fromLatin1(png.toBase64());
}
void AppController::pollRdsAf() {
    const bool eligible = config_.audio.rds_af_follow && config_.audio.rds_enabled && config_.demod.mode == "WFM"
        && freeTuning() && sourceIndex() >= 2 && activeVfo() == 0 && !scanning_ && !pass_ && !followingP25()
        && !daily_ && !iqScheduleTimer_.isActive() && !bankActive() && !burstArmed_ && !txBusy_ && !powerMeasurement_
        && !recordingIq() && !recordingAudio();
    if (!eligible) {
        if (const auto original=rdsAf_.cancel(tunedFrequency()); original && !scanning_ && !pass_ && !followingP25() && !recordingIq() && !recordingAudio() && config_.demod.mode=="WFM") tuneTo(*original);
        return;
    }
    for (int id = 1; id < kMaxVfos; ++id) if (config_.hasVfo(id)) { rdsAf_ = {}; return; }
    if (!afClock_.isValid()) afClock_.start();
    if (const auto target = rdsAf_.update(afClock_.elapsed(), tunedFrequency(), lastStats_.rds, lastStats_.channelPowerDb))
        if (!tuneTo(*target)) { if (const auto original = rdsAf_.cancel(tunedFrequency())) tuneTo(*original); }
}
void AppController::pollAfc() {
    if (!engine_ || scanning_) return;
    for (int id=0;id<kMaxVfos;++id) {
        auto m=engine_->nativeChannel(id); if (!m || m->kind!=radio::RxKind::Afc) continue;
        if (!config_.hasVfo(id)) continue;
        const auto r=m->reading();
        const auto hz=id==0 ? tunedFrequency() : config_.auxiliary(id).frequency;
        const auto bw=id==0 ? bandwidthHz() : config_.auxiliary(id).bandwidth_hz;
        const auto& mode=id==0 ? config_.demod.mode : config_.auxiliary(id).mode;
        // The estimator measures residual offset from the filtered IF, not the dial.
        if (mode.starts_with("X-") || r.frequency!=hz+ifCenterShift(mode,bw) || !(r.rate>0) ||
            r.samples<r.rate*.20 || !(r.power>=-70) || !(std::abs(r.offset)>=2 && std::abs(r.offset)<=bw*.45)) continue;
        const auto next=hz+std::round(std::clamp(r.offset*.6,-bw*.1,bw*.1));
        const auto [lo,hi]=tuningRange(sampleRate(),bw,mode);
        if (!validReceiveFrequency(next) || next-centerFrequency()<lo || next-centerFrequency()>hi) continue;
        if (!id) setTunedOffset(next-centerFrequency());
        else {
            config_.auxiliary(id).frequency=next;
            if (!applyChannel(id,false)) { config_.auxiliary(id).frequency=hz; continue; }
            emit settingsChanged(); scheduleSave();
        }
    }
}
QVariantMap AppController::txState() const {
    QVariantList rows;
    for (auto& c : txChannels_) for (auto& m : radio::txModules) if (m.mode==c.mode) rows.append(QVariantMap{{"label",uiText(m.label)},{"offset",c.offset}});
    static constexpr const char* phases[]={"idle","armed","starting","keyed","stopping"};
    return {{"channels",rows},{"paddlePort",paddleName_},{"busy",txBusy_},{"ptt",phases[static_cast<int>(ptt_)]},{"canArm",sourceIndex()!=2 || deviceCapabilities_.fullDuplexTx},{"remoteArmed",bool(remotePtt_)},{"status",txStatus_},{"file",lastTxFile_}};
}
bool AppController::addTxChannel(const QString& key,const QVariantMap& options) {
    if (txBusy_ || txChannels_.size()>=16) return false;
    auto m=std::find_if(std::begin(radio::txModules),std::end(radio::txModules),[&](auto& v){return key==v.id;});
    if (m==std::end(radio::txModules)) return false;
    radio::TxChannel c; c.mode=m->mode; c.offset=options.value("offset",0).toDouble(); c.text=options.value("text","SDRX TEST").toString().toStdString();
    c.tone=options.value("tone",1000).toDouble(); c.deviation=options.value("deviation",c.mode==radio::TxMode::Wfm?75000:2500).toDouble();
    c.baud=options.value("baud",45.45).toDouble(); c.shift=options.value("shift",170).toDouble();
    c.source=options.value("source","NOCALL").toString().toStdString(); c.destination=options.value("destination","APRS").toString().toStdString();
    c.microphone=c.mode<=radio::TxMode::Dsb && options.value("microphone").toBool();
    if (c.mode==radio::TxMode::Cw && options.value("manualKey").toBool()) c.straightKey=cwKey_;
    if (c.mode==radio::TxMode::Cw && options.value("paddle").toBool()) {
        if (!paddlePort_.connected()) { emit errorOccurred(uiText("请先连接 USB 串口电键")); return false; }
        c.straightKey.reset(); c.paddle=paddleContacts_; c.paddleWpm=options.value("wpm",20).toUInt();
    }
    c.sweepEnd=options.value("sweepEnd",10000).toDouble(); c.sweepStep=options.value("sweepStep",1000).toDouble();
    c.dwellMs=options.value("dwellMs",100).toInt();
    c.tvWidthKhz=options.value("tvKhz",8000).toInt();
    c.symbolRate=options.value("symbols",250000).toInt();
    c.bindAddress=options.value("listen","127.0.0.1").toString().trimmed().toStdString();
    c.listenPort=options.value("port",c.mode==radio::TxMode::RemoteInput ? 9090 : 7355).toInt();
    c.dac=options.value("dac",0).toInt(); c.function=options.value("function",0).toInt();
    c.input=fsPath(options.value("input").toUrl().toLocalFile());
    if ((c.mode==radio::TxMode::Atv625 || c.mode==radio::TxMode::Atv525) && !c.input.empty()) {
        radio::TelevisionFormat format{c.mode==radio::TxMode::Atv625};
        QImageReader reader(options.value("input").toUrl().toLocalFile());
        reader.setScaledSize(QSize(format.width,format.height()));
        const auto image=reader.read().scaled(format.width,format.height()).convertToFormat(QImage::Format_Grayscale8);
        if (image.isNull()) {emit errorOccurred(uiText("无法读取电视图像"));return false;}
        for (int y=0;y<image.height();++y) c.picture.insert(c.picture.end(),image.constScanLine(y),image.constScanLine(y)+image.width());
    }
    if (c.text.size()>512) { emit errorOccurred(uiText("电文最多 512 字节")); return false; }
    invalidatePtt();
    txChannels_.push_back(std::move(c)); emit txChanged(); return true;
}
void AppController::removeTxChannel(int i) {
    if (!txBusy_ && i>=0 && std::size_t(i)<txChannels_.size()) { invalidatePtt(); txChannels_.erase(txChannels_.begin()+i); emit txChanged(); }
}
bool AppController::runTransmitter(const QString& output,const QVariantMap& opts) {
    if (output=="hardware" || ptt_!=Ptt::Idle) return false;
    return beginTransmitter(output,opts);
}
bool AppController::armPtt(bool enable) {
    if (!enable) { releasePtt(); return true; }
    if (txBusy_ || txChannels_.empty() || (engine_ && sourceIndex()==2 && !deviceCapabilities_.fullDuplexTx)) return false;
    remotePttTimer_.stop(); remotePtt_.reset();
    ptt_=Ptt::Armed; txStatus_=uiText("按住 PTT 发射"); emit txChanged(); return true;
}
void AppController::invalidatePtt() {
    if (ptt_!=Ptt::Armed) return;
    remotePttTimer_.stop(); remotePtt_.reset(); ptt_=Ptt::Idle;
    txStatus_=uiText("发射设置或输入已变更，授权已撤销"); emit txChanged();
}
bool AppController::armRemotePtt(const QVariantMap& options) {
    invalidatePtt();
    if (options.value("endpoint").toString().trimmed().isEmpty() || txBusy_ || txChannels_.empty()
        || (engine_ && sourceIndex()==2 && !deviceCapabilities_.fullDuplexTx)) return false;
    auto grant=std::make_shared<RemotePttGrant>();
    grant->options=options;
    if (!options.contains("frequency")) grant->options["frequency"]=centerFrequency();
    grant->channels=txChannels_; grant->paddle=paddleName_; grant->source=sourceId();
    if (!grant->inspect(true,false)) {
        txStatus_=uiText("无法确认发射输入，请检查文件或麦克风"); emit txChanged(); return false;
    }
    constexpr int lifetime=30;
    remotePttDeadline_=std::chrono::steady_clock::now()+std::chrono::seconds(lifetime);
    grant->expiresUtc=QDateTime::currentMSecsSinceEpoch()+lifetime*1000;
    remotePtt_=std::move(grant); ptt_=Ptt::Armed;
    remotePttTimer_.start(1000);
    return checkRemotePtt(false);
}
bool AppController::checkRemotePtt(bool lockInputs) {
    if (ptt_!=Ptt::Armed || !remotePtt_) return false;
    if (remotePtt_->source!=sourceId() || remotePtt_->paddle!=paddleName_ || !remotePtt_->inspect(false,lockInputs)) {
        invalidatePtt(); return false;
    }
    const auto remaining=std::min<qint64>(remotePtt_->expiresUtc-QDateTime::currentMSecsSinceEpoch(),
        std::chrono::duration_cast<std::chrono::milliseconds>(remotePttDeadline_-std::chrono::steady_clock::now()).count());
    if (remaining<=0) {
        remotePttTimer_.stop(); remotePtt_.reset(); ptt_=Ptt::Idle;
        txStatus_=uiText("API 发射授权已过期，请重新确认"); emit txChanged(); return false;
    }
    if (!lockInputs) {
        txStatus_=uiText("API 仅可触发一次，授权将在 %1 秒后过期").arg((remaining+999)/1000);
        emit txChanged();
    }
    return true;
}
bool AppController::triggerRemotePtt() {
    if (!checkRemotePtt(true)) return false;
    remotePttTimer_.stop();
    auto grant=std::exchange(remotePtt_,{});
    if (beginTransmitter("hardware",grant->options,grant)) return true;
    releasePtt(); return false;
}
bool AppController::pressPtt(const QVariantMap& opts) {
    if (ptt_!=Ptt::Armed || remotePtt_) return false;
    if (beginTransmitter("hardware",opts)) return true;
    releasePtt(); return false;
}
void AppController::releasePtt() {
    setCwKey(false);
    remotePttTimer_.stop(); remotePtt_.reset();
    if (ptt_==Ptt::Idle || ptt_==Ptt::Stopping) return;
    if (ptt_==Ptt::Armed) { ptt_=Ptt::Idle; txStatus_=uiText("PTT 未启用"); }
    else { txCancel_=true; ptt_=Ptt::Stopping; txStatus_=uiText("正在关闭发射流"); }
    emit txChanged();
}
void AppController::stopTransmitter() {
    if (ptt_!=Ptt::Idle) releasePtt();
    else if (txBusy_) txCancel_=true;
}
bool AppController::beginTransmitter(const QString& output,const QVariantMap& opts,std::shared_ptr<RemotePttGrant> grant) {
    auto channels=grant ? std::move(grant->channels) : txChannels_;
    if (txBusy_ || channels.empty()) return false;
    if (!paddlePort_.connected() && std::any_of(channels.begin(),channels.end(),[](const auto& ch){return bool(ch.paddle);})) {
        emit errorOccurred(uiText("请先连接 USB 串口电键")); return false;
    }
    radio::OutputSpec s; s.rate=opts.value("rate",240000).toInt(); s.seconds=opts.value("seconds",5).toInt();
    s.frequency=opts.value("frequency",centerFrequency()).toDouble(); s.gain=opts.value("gain",0).toDouble();
    s.endpoint=opts.value("endpoint").toString().trimmed().toStdString(); s.port=opts.value("port",7355).toInt();
    pendingTxFile_.clear();
    if (output=="file") {
        if (!QDir().mkpath(recordingDirectory())) { emit errorOccurred(uiText("无法创建输出目录")); return false; }
        pendingTxFile_=QDir(recordingDirectory()).filePath("tx_"+QUuid::createUuid().toString(QUuid::Id128)+".sdriq"); s.file=fsPath(pendingTxFile_);
    } else if (output=="udp") s.type=radio::Output::Udp;
    else if (output=="remote") s.type=radio::Output::Remote;
    else if (output=="hardware") {
        if (sourceIndex()==2 && engine_ && (!deviceCapabilities_.fullDuplexTx || s.endpoint != config_.source.device_args)) {
            emit errorOccurred(uiText("同时收发需要当前设备报告全双工能力，TX 设备参数须与 RX 相同")); return false;
        }
        if (s.endpoint.empty() || !validReceiveFrequency(s.frequency) || !std::isfinite(s.gain) || s.seconds<1 || s.seconds>120) {
            emit errorOccurred(uiText("请检查发射设备、中心频率、增益和时限")); return false;
        }
        const auto centers=opts.value("centers").toString().trimmed();
        if (!centers.isEmpty()) {
            const auto items=centers.split(QRegularExpression("[,，\\s]+"),Qt::SkipEmptyParts);
            for (const auto& item:items) { bool ok=false; double hz=item.toDouble(&ok); if (!ok || !validReceiveFrequency(hz)) { emit errorOccurred(uiText("硬件频点须为 Hz 数值")); return false; } s.centers.push_back(hz); }
            if (s.centers.empty()) return false;
            s.frequency=s.centers.front(); s.centerDwellMs=opts.value("centerDwellMs",200).toInt();
        }
        s.type=radio::Output::Hardware;
        ptt_=Ptt::Starting;
    } else return false;
    setCwKey(false); txCancel_=false; txBusy_=true;
    txStatus_=s.type==radio::Output::Hardware ? uiText("正在打开发射流") : uiText("正在输出 I/Q");
    const auto generation=++txGeneration_;
    txJob_.setFuture(QtConcurrent::run([this,channels=std::move(channels),grant=std::move(grant),s,generation]() -> QString {
        try {
            radio::transmit(channels,s,txCancel_,[this,generation] {
                QMetaObject::invokeMethod(this,[this,generation] {
                    if (txGeneration_!=generation || ptt_!=Ptt::Starting) return;
                    ptt_=Ptt::Keyed; txStatus_=uiText("PTT 发射中"); emit txChanged();
                },Qt::QueuedConnection);
            });
            return {};
        } catch (const std::exception& e) { return QString::fromUtf8(e.what()); }
    }));
    emit txChanged(); return true;
}
void AppController::playTxFile() { if (!lastTxFile_.isEmpty()) loadWavFile(QUrl::fromLocalFile(lastTxFile_)); }
} // namespace sdrx
