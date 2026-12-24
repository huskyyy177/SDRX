#include "app/AppController.h"
#include "app/AppControllerUtils.h"
#include "audio/VstEffect.h"
#include <QDir>
#include <QDirIterator>
#include <QtConcurrentRun>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QRegularExpression>

namespace sdrx {
namespace {
QString workspacePath(const QString& directory, const QString& name) {
    static const QRegularExpression valid(QStringLiteral(R"(^[\p{L}\p{N}_ -]{1,48}$)"));
    if (name.isEmpty() || name != name.trimmed() || !valid.match(name).hasMatch()) return {};
    return QDir(directory).filePath("workspaces/rx-" + name + ".toml");
}
struct ShortcutSpec { const char* id; const char* label; const char* key; };
constexpr ShortcutSpec actions[] = {
    {"open", "打开 IQ 文件", "Ctrl+O"}, {"settings", "设置", "Ctrl+,"},
    {"bookmarks", "频率管理", "Ctrl+B"}, {"frequency", "输入频率", "Ctrl+L"},
    {"receive", "开始 / 停止接收", "F5"}, {"tools", "信号工具", "Ctrl+Shift+T"},
    {"audioAnalyzer", "音频分析", "Ctrl+Shift+A"},
    {"up", "上调一个步进", "Alt+Up"}, {"down", "下调一个步进", "Alt+Down"},
    {"mark", "收藏当前频率", "Ctrl+Shift+B"}, {"wide", "增大带宽", "Alt+]"}, {"narrow", "减小带宽", "Alt+["},
    {"NFM", "NFM", "Alt+1"}, {"AM", "AM", "Alt+2"}, {"WFM", "WFM", "Alt+3"}, {"USB", "USB", "Alt+4"},
    {"LSB", "LSB", "Alt+5"}, {"CW", "CW", "Alt+6"}, {"DSB", "DSB", "Alt+7"}, {"RAW", "RAW", "Alt+8"}
};
}
QVariantList AppController::shortcuts() const {
    QVariantList rows;
    for (auto a : actions) {
        const auto it = config_.shortcuts.find(a.id);
        const auto key = it == config_.shortcuts.end() ? QString::fromLatin1(a.key) : QString::fromStdString(it->second);
        rows.append(QVariantMap{{"action", a.id}, {"label", uiText(a.label)}, {"key", key}, {"standard", a.key}});
    }
    return rows;
}
bool AppController::setShortcut(const QString& action, const QString& text) {
    const auto seq = QKeySequence::fromString(text.trimmed(), QKeySequence::PortableText);
    const auto portable = seq.toString(QKeySequence::PortableText);
    if (!text.trimmed().isEmpty() && (seq.count() != 1 || seq[0].key() == Qt::Key_unknown || portable.isEmpty())) {
        emit errorOccurred(uiText("请输入一个有效的组合键")); return false;
    }
    bool found = false;
    for (const auto& item : shortcuts()) {
        const auto row = item.toMap();
        if (row["action"].toString() == action) found = true;
        else if (!portable.isEmpty() && QKeySequence::fromString(row["key"].toString(), QKeySequence::PortableText) == seq) {
            emit errorOccurred(uiText("快捷键已用于 %1").arg(row["label"].toString())); return false;
        }
    }
    if (!found) return false;
    config_.shortcuts[action.toStdString()] = portable.toStdString();
    scheduleSave(); emit shortcutsChanged(); return true;
}
QStringList AppController::workspaceNames() const {return workspaceNames_;}
void AppController::refreshWorkspaceNames() {
    if (workspaceScan_) *workspaceScan_=true;
    const auto token=workspaceScan_=std::make_shared<std::atomic_bool>(false);
    auto* watcher=new QFutureWatcher<QStringList>(this);
    connect(watcher,&QFutureWatcher<QStringList>::finished,this,[this,token,watcher]{
        watcher->deleteLater();
        if (workspaceScan_!=token || *token) return;
        workspaceScan_.reset();
        auto names=watcher->result();
        if (workspaceNames_!=names) {workspaceNames_=std::move(names);emit workspacesChanged();}
    });
    watcher->setFuture(QtConcurrent::run([directory=configDirectory_,token] {
        QStringList names;
        QDirIterator files(QDir(directory).filePath("workspaces"),{"rx-*.toml"},QDir::Files|QDir::NoSymLinks);
        while (!*token && files.hasNext()) {
            files.next();const auto file=files.fileName();
            const auto name=file.mid(3,file.size()-8);
            if (!workspacePath(directory,name).isEmpty()) names<<name;
        }
        names.sort(Qt::CaseInsensitive);return names;
    }));
}
bool AppController::saveWorkspace(const QString& name, const QVariantMap& layout, bool replace) {
    auto path = workspacePath(configDirectory_, name);
    if (path.isEmpty() || (!replace && QFileInfo::exists(path))) {
        emit errorOccurred(uiText("请输入新工作区名称（1–48 个字母、数字、空格、连字符或下划线）")); return false;
    }
    if (!QDir(configDirectory_).mkpath("workspaces")) { emit errorOccurred(uiText("无法创建工作区目录")); return false; }
    QJsonArray effects;
    for (int route = -1; route < kMaxVfos; ++route) if (auto effect = audioEffects_[route + 1]) {
        QJsonArray values;
        for (const auto& row : effect->parameters()) values.append(row.toMap().value("value").toDouble());
        effects.append(QJsonObject{{"route", route}, {"file", effectPaths_[route + 1]}, {"bypass", effect->bypassed()}, {"parameters", values}});
    }
    auto snapshot = config_;
    snapshot.workspaceState = QJsonDocument(QJsonObject{{"version", 1}, {"layout", QJsonObject::fromVariantMap(layout)},
        {"activeVfo", activeVfo()}, {"effects", effects}}).toJson(QJsonDocument::Compact).toStdString();
    std::string error;
    if (!snapshot.save(controller_detail::fsPath(path), &error)) { emit errorOccurred(QString::fromStdString(error)); return false; }
    if (!workspaceNames_.contains(name)) {workspaceNames_<<name;workspaceNames_.sort(Qt::CaseInsensitive);}
    refreshWorkspaceNames();emit workspacesChanged();return true;
}
bool AppController::restoreWorkspace(const QString& name) {
    const auto path = workspacePath(configDirectory_, name);
    if (!QFileInfo(path).isFile() || !config_.writable) return false;
    if (recordingIq() || recordingAudio() || iqScheduleTimer_.isActive() || daily_ || bankActive() || burstArmed_ || txBusy_) {
        emit errorOccurred(uiText("请先结束当前录制或发射任务，再切换工作区")); return false;
    }
    std::string warning;
    auto next = AppConfig::load(controller_detail::fsPath(path), &warning);
    const auto state = QJsonDocument::fromJson(QByteArray::fromStdString(next.workspaceState)).object();
    if (!next.writable || !warning.empty() || state["version"].toInt() != 1) {
        emit errorOccurred(uiText("工作区文件无法读取或版本不受支持")); return false;
    }
    decltype(audioEffects_) effects{};
    decltype(effectPaths_) paths{};
    for (const auto item : state["effects"].toArray()) {
        const auto row = item.toObject(); const int id = row["route"].toInt(-2);
        if (id < -1 || id >= kMaxVfos || (id >= 0 && !next.hasVfo(id))) return false;
        QString error;
        paths[id + 1] = row["file"].toString();
        auto& effect = effects[id + 1];
        effect = VstEffect::load(controller_detail::fsPath(paths[id + 1]), error);
        if (!effect) { emit errorOccurred(error); return false; }
        const auto parameters = row["parameters"].toArray();
        for (int i = 0; i < parameters.size(); ++i) effect->setParameter(i, parameters[i].toDouble());
        effect->setBypassed(row["bypass"].toBool());
    }
    // Bookmarks, keyboard bindings and calibration belong to the operator.
    next.bookmarks = config_.bookmarks; next.shortcuts = config_.shortcuts;
    next.display.calibration = config_.display.calibration;
    next.workspaceState.clear();
    const bool resume = running_;
    const int oldVfo = selectedVfo_;
    const auto previous = config_;
    setScanning(false);
    destroyEngine();
    next.adoptFileRevision(config_);
    next.disabledPlugins=config_.disabledPlugins; // Installation policy belongs to this profile.
    next.writable=config_.writable;
    config_ = std::move(next);
    selectedVfo_ = state["activeVfo"].toInt();
    if (selectedVfo_ < 0 || selectedVfo_ >= kMaxVfos || !config_.hasVfo(selectedVfo_)) selectedVfo_ = 0;
    audioEffects_.swap(effects); effectPaths_.swap(paths);
    createEngine();
    if (engine_ && resume) start();
    if (!engine_ || (resume && !running_)) {
        destroyEngine(); config_ = previous; selectedVfo_ = oldVfo;
        audioEffects_.swap(effects); effectPaths_.swap(paths);
        createEngine(); if (resume && engine_) start();
        emit errorOccurred(uiText("工作区信号源无法启用，已恢复原设置")); return false;
    }
    effectRoute_ = -1;
    emit audioEffectChanged(); emit devicesChanged(); emit frontendChanged(); emit sourceChanged();
    emit tuningChanged(); emit demodChanged(); emit audioChanged(); emit displayChanged();
    emit languageChanged(); emit localizedModelsChanged(); emit scanningChanged(); emit recordingChanged();
    emit workspaceRestored(state["layout"].toObject().toVariantMap());
    refreshStats(); scheduleSave(); return true;
}
}
