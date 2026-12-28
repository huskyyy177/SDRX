#pragma once
#include "app/UiText.h"

#include "app/AppController.h"
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQuickWindow>
#include <QDir>
#include <QLockFile>
#include <map>

namespace sdrx {
// Each window owns its acquisition stream, DSP, VFO bank and profile. The
// declaration order keeps the QML context and controller alive during teardown.
class ReceiverWindows : public QObject {
    struct Session {
        std::unique_ptr<QLockFile> lock;
        std::unique_ptr<AppController> receiver;
        std::unique_ptr<QQmlContext> context;
        std::unique_ptr<QQuickWindow> window;
    };
public:
    ReceiverWindows(QQmlApplicationEngine& engine, AppController& main, QString profiles)
        : engine_(engine), main_(main), profiles_(std::move(profiles)) {
        watch(main_);
    }
    AppController* createTestWindow() {
        const auto count=sessions_.size();
        open(main_);
        return count==sessions_.size() ? nullptr : sessions_.rbegin()->second->receiver.get();
    }
private:
    void watch(AppController& receiver) {
        connect(&receiver, &AppController::independentReceiverRequested, this, [this, &receiver] { open(receiver); });
    }
    void open(AppController& origin) {
        int slot = 2;
        while (sessions_.contains(slot)) ++slot;
        if (slot > 8) { emit origin.errorOccurred(uiText("已打开 RX1–RX8（含主窗口），请先关闭一个接收窗口")); return; }
        const auto profile = QDir(profiles_).filePath(QStringLiteral("receivers/RX%1").arg(slot));
        auto session = std::make_unique<Session>();
        session->lock=std::make_unique<QLockFile>(QDir(profile).filePath("receiver.lock"));
        session->lock->setStaleLockTime(0);
        if (!QDir().mkpath(profile) || !session->lock->tryLock()) {
            emit origin.errorOccurred(uiText("此接收窗口的配置目录正在使用或不可写")); return;
        }
        session->receiver = std::make_unique<AppController>(profile, QDir(profile).filePath("logs"));
        auto* receiver = session->receiver.get();
        receiver->setSetting("display.language", main_.uiLanguage());
        connect(receiver, &AppController::languageChanged, &main_, [this, receiver] { main_.setSetting("display.language", receiver->uiLanguage()); });
        connect(&main_, &AppController::languageChanged, receiver, [this, receiver] { receiver->setSetting("display.language", main_.uiLanguage()); });
        watch(*receiver);
        session->context = std::make_unique<QQmlContext>(engine_.rootContext());
        session->context->setContextProperty("app", receiver);
        session->context->setContextProperty("receiverSlot", slot);
        QQmlComponent component(&engine_, QUrl("qrc:/qml/Main.qml"));
        std::unique_ptr<QObject> root(component.create(session->context.get()));
        auto* window = qobject_cast<QQuickWindow*>(root.get());
        if (!window) { emit origin.errorOccurred(component.errorString()); return; }
        root.release(); session->window.reset(window);
        connect(window, &QWindow::visibleChanged, this, [this, slot](bool visible) {
            if (!visible) QTimer::singleShot(0, this, [this, slot] { sessions_.erase(slot); });
        });
        sessions_.emplace(slot, std::move(session));
    }
    QQmlApplicationEngine& engine_;
    AppController& main_;
    QString profiles_;
    std::map<int, std::unique_ptr<Session>> sessions_;
};
} // namespace sdrx
