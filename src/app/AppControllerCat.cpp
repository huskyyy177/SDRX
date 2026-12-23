#include "app/UiText.h"
#include "app/AppController.h"
#include "app/AppControllerUtils.h"
#include "app/CatSerial.h"
#include "app/RigControl.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QSaveFile>
#include <QDir>
#include <QFileInfo>

namespace sdrx {
using controller_detail::qstr;

RigReceiver AppController::rigReceiver() {
    RigReceiver rig;
    rig.active = [this] { return activeVfo(); };
    rig.select = [this](int id) { if (!config_.hasVfo(id)) return false; setActiveVfo(id); return true; };
    rig.frequency = [this] { return qRound64(activeFrequency()); };
    rig.tune = [this](qint64 hz) { if (scanning_) setScanning(false); return tuneActive(double(hz)); };
    rig.mode = [this] { auto mode = demodModes().value(activeMode()).toLatin1(); return mode == "NFM" ? QByteArray("FM") : mode; };
    rig.width = [this] { return qRound(activeBandwidth()); };
    rig.setMode = [this](QByteArray code, int width) {
        if (code == "FM" || code == "FMN") code = "NFM";
        if (!demodModes().contains(QString::fromLatin1(code)) || width > maxBandwidthHz()
            || (width && width < minimumBandwidth(code.toStdString(),tuningLimitRate()))) return false;
        if (scanning_) setScanning(false);
        const auto mode = code.toStdString();
        return applyActivePreset(activeFrequency(), mode, width ? width : modeDefaultBandwidth(demodModes().indexOf(QString::fromLatin1(code))));
    };
    return rig;
}

bool AppController::openSharpPanel(const QUrl& plugin,const QUrl& dependencies) {
    const QDir installation(QCoreApplication::applicationDirPath());
    const QFileInfo dll(plugin.toLocalFile());
    if (sharpPanel_.state()!=QProcess::NotRunning || !installation.exists("SdrxSharpBridge.exe") || !plugin.isLocalFile() || !dll.isFile() ||
        dll.suffix().compare("dll",Qt::CaseInsensitive) || !dependencies.isLocalFile() || !QFileInfo(dependencies.toLocalFile()).isDir()) {
        emit errorOccurred(uiText("请选择 SDR# 面板 DLL 和对应的依赖目录，并关闭已打开的面板")); return false;
    }
    // Legacy panels can store their settings beside Application.ExecutablePath.
    const auto key=QCryptographicHash::hash(dll.canonicalFilePath().toUtf8(),QCryptographicHash::Sha256).toHex().left(24);
    const QDir local(QDir(configDirectory_).filePath("sharp-panels/"+QString::fromLatin1(key)));
    if (!QDir().mkpath(local.path())) return false;
    for (const auto* name : {"SdrxSharpBridge.exe","SdrxSharpBridge32.exe"}) {
        QFile source(installation.filePath(name));
        if (!source.open(QIODevice::ReadOnly)) return false;
        const auto bytes=source.readAll(); QFile existing(local.filePath(name));
        if (existing.open(QIODevice::ReadOnly) && existing.size()==bytes.size() && existing.readAll()==bytes) continue;
        existing.close(); QSaveFile copy(local.filePath(name));
        if (!copy.open(QIODevice::WriteOnly) || copy.write(bytes)!=bytes.size() || !copy.commit()) {emit errorOccurred(copy.errorString()); return false;}
    }
    auto rx=rigReceiver(); rx.sharpQuery=[this](const QByteArray& key)->QByteArray {
        if (key=="sdrx_center") return QByteArray::number(qRound64(centerFrequency()));
        if (key=="sdrx_rate") return QByteArray::number(qRound64(sampleRate()));
        if (key=="sdrx_ps") return QByteArray("b64:")+rdsStation().toUtf8().toBase64();
        if (key=="sdrx_running") return running() ? "1" : "0";
        return {};
    };
    auto listener=std::make_unique<RigControl>(std::move(rx),[]{});
    if (!listener->listen(0)) { emit errorOccurred(listener->status()); return false; }
    sharpPanel_.setProgram(local.filePath("SdrxSharpBridge.exe"));
    sharpPanel_.setArguments({dll.absoluteFilePath(),dependencies.toLocalFile(),QString::number(listener->port()),QString::number(QCoreApplication::applicationPid())});
    sharpPanel_.setWorkingDirectory(local.path());
    sharpRig_=std::move(listener); sharpStatus_=uiText("正在打开 SDR# 面板"); emit sharpStatusChanged(); sharpPanel_.start(); return true;
}
void AppController::initializeCat() {
    connect(&sharpPanel_,&QProcess::readyReadStandardOutput,this,[this]{
        const auto line=QString::fromLocal8Bit(sharpPanel_.readAllStandardOutput()).trimmed();
        if (line.startsWith("READY ")) { sharpStatus_=line.mid(6); emit sharpStatusChanged(); }
    });
    connect(&sharpPanel_,&QProcess::finished,this,[this](int code,QProcess::ExitStatus reason){
        if (reason==QProcess::NormalExit && code==3 && sharpPanel_.program().endsWith("SdrxSharpBridge.exe")) {
            sharpPanel_.readAllStandardError();
            sharpPanel_.setProgram(QDir(sharpPanel_.workingDirectory()).filePath("SdrxSharpBridge32.exe"));
            sharpPanel_.start(); return;
        }
        sharpRig_.reset();
        if (code || reason==QProcess::CrashExit) {
            sharpStatus_=uiText("SDR# 面板已退出")+QStringLiteral(" · ")+QString::fromLocal8Bit(sharpPanel_.readAllStandardError()).trimmed().left(500);
            emit errorOccurred(sharpStatus_);
        } else sharpStatus_.clear();
        emit sharpStatusChanged();
    });
    connect(&sharpPanel_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if (error!=QProcess::FailedToStart) return;
        sharpRig_.reset(); sharpStatus_=sharpPanel_.errorString(); emit sharpStatusChanged(); emit errorOccurred(sharpStatus_);
    });
    rig_ = std::make_unique<RigControl>(rigReceiver(), [this] { emit catChanged(); });
    connect(this, &AppController::settingsChanged, this, [this] { if (rig_) rig_->localChanged(); });
    CatReceiver receiver;
    receiver.frequency = [this](int vfo) { return qRound64(vfo ? config_.secondary.frequency : tunedFrequency()); };
    receiver.tune = [this](int vfo, qint64 hz) {
        if (vfo && !config_.secondary.enabled) return false;
        if (scanning_) setScanning(false);
        return vfo ? setSetting("secondary.frequency", double(hz)) : tuneTo(double(hz));
    };
    receiver.mode = [this] {
        constexpr char codes[] = {'4', '5', '4', '2', '1', '3', '5', '0'};
        const int index = activeMode();
        return index >= 0 && index < static_cast<int>(std::size(codes)) ? codes[index] : '0';
    };
    receiver.setMode = [this](char code) {
        // The two modes with a shared CAT code keep their current variant when possible.
        int index = -1;
        switch (code) {
        case '0': index = 7; break;
        case '1': index = 4; break;
        case '2': index = 3; break;
        case '3': index = 5; break;
        case '4': index = activeMode() == 2 ? 2 : 0; break;
        case '5': index = activeMode() == 6 ? 6 : 1; break;
        default: return false;
        }
        if (scanning_) setScanning(false);
        setActiveMode(index);
        return activeMode() == index;
    };
    receiver.activeVfo = [this] { return activeVfo(); };
    receiver.setActiveVfo = [this](int index) { setActiveVfo(index); return activeVfo() == index; };
    cat_ = std::make_unique<CatSerial>(std::move(receiver), [this](const QString& error) {
        catStatus_ = error;
        emit catChanged();
    });
}
QVariantMap AppController::rigControl() const {
    return {{"active", rig_ && rig_->active()}, {"status", rig_ ? rig_->status() : QString{}},
            {"client", config_.rig_client}, {"host", qstr(config_.rig_host)}, {"port", config_.rig_port}};
}
bool AppController::startRigControl(bool client, const QString& host, int port) {
    if (!rig_ || rig_->active() || port < 1 || port > 65535 || (client && host.trimmed().isEmpty())) return false;
    config_.rig_client = client; config_.rig_port = port;
    if (client) config_.rig_host = host.trimmed().toStdString();
    scheduleSave();
    if (client) rig_->connectRig(host.trimmed(), quint16(port));
    else if (!rig_->listen(quint16(port))) return false;
    return true;
}
void AppController::stopRigControl() { rig_->stop(); }
QString AppController::catPort() const { return qstr(config_.cat_port); }
bool AppController::catConnected() const { return cat_ && cat_->connected(); }
void AppController::refreshCatPorts() {
    catPorts_ = CatSerial::availablePorts();
    emit catChanged();
}
void AppController::setCatPort(const QString& port) {
    if (catConnected() || (!port.isEmpty() && !catPorts_.contains(port))) return;
    config_.cat_port = port.toStdString();
    scheduleSave();
    emit catChanged();
}
void AppController::toggleCat() {
    if (cat_->connected()) {
        cat_->close();
        catStatus_ = uiText("串口已断开");
    } else {
        QString error;
        if (cat_->open(catPort(), error)) catStatus_ = uiText("%1 已连接").arg(catPort());
        else catStatus_ = error;
    }
    emit catChanged();
}

} // namespace sdrx
