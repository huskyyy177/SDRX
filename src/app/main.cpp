#include "app/AppController.h"
#include "app/NetworkCheck.h"
#include "app/ReleaseCheck.h"
#include "app/PairAnalyzer.h"
#include "plugin/PluginWorker.h"
#include "app/RemoteControl.h"
#include "app/McpServer.h"
#include "app/ReceiverWindows.h"
#include "app/ReceiverBenchmark.h"
#include "app/AudioBenchmark.h"
#include <QTranslator>
#include <QLocale>
#include "app/SmokeTest.h"
#include "log/Log.h"
#include "ui/SpectrumItem.h"
#include "ui/ScfPlot.h"
#include "ui/AudioPlot.h"
#include "ui/EarthSurface.h"
#include "ui/ProgrammeGuide.h"
#include "ui/Theme.h"

#include <QDir>
#include <QTemporaryDir>
#include <QFileInfo>
#if defined(_WIN32) && SDRX_HAS_SOAPY
#include <SoapySDR/Modules.hpp>
#include <SoapySDR/Version.h>
#endif
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QLockFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <filesystem>
#include <csignal>
#include <cstdio>
#include <cstring>

namespace {

volatile std::sig_atomic_t interrupted = 0;
void requestQuit(int) { interrupted = 1; }

int runHeadless(QGuiApplication& application, const QString& configDirectory, const QString& logDirectory,
                int port, int durationSeconds, int wsPort, int grpcPort, int rtlPort,const QString& rtlBind, const QString& sharedKey) {
    if (port < 1 || port > 65535 || durationSeconds < 0 || durationSeconds > 86400) {
        spdlog::error("Invalid --rigctl-port or --duration"); return 2;
    }
    sdrx::AppController receiver(configDirectory, logDirectory, nullptr, false);
    QObject::connect(&receiver, &sdrx::AppController::errorOccurred, &application,
        [](const QString& message) { spdlog::error("{}", message.toStdString()); });
    if (!receiver.startRigControl(false, {}, port)) { spdlog::error("{}", receiver.rigControl()["status"].toString().toStdString()); return 2; }
    sdrx::RemoteControl api(receiver);
    QString error;
    if (!api.start(wsPort, grpcPort, error,rtlPort,rtlBind)) { spdlog::error("{}", error.toStdString()); return 2; }
    if (!sharedKey.isNull()) {
        std::string detail;
        receiver.broadcast()->sharedIq = sdrx::SharedIq::create(sharedKey.toStdString(), detail);
        if (!receiver.broadcast()->sharedIq) { spdlog::error("{}", detail); return 2; }
    }
    receiver.start();
    if (!receiver.running() && !receiver.reconnectPending()) return 2;
    QObject::connect(&receiver, &sdrx::AppController::runningChanged, &application, [&] {
        if (!receiver.running() && !receiver.reconnectPending()) application.quit();
    });
    std::signal(SIGINT, requestQuit);
    std::signal(SIGTERM, requestQuit);
    QTimer interruptTimer;
    QObject::connect(&interruptTimer, &QTimer::timeout, &application, [&] { if (interrupted) application.quit(); });
    interruptTimer.start(100);
    if (durationSeconds) QTimer::singleShot(durationSeconds * 1000, &application, &QCoreApplication::quit);
    spdlog::info("Headless RX ready on 127.0.0.1:{}", port);
    const auto result = application.exec();
    receiver.stopRigControl(); receiver.stop();
    return result;
}

} // namespace

int main(int argc, char* argv[]) {
    const bool mcp=argc>1 && std::strcmp(argv[1],"--mcp")==0;
    const bool bridge=argc>1 && std::strcmp(argv[1],"--mcp-connect")==0;
    if ((mcp || bridge) && !sdrx::McpServer::prepareStdio()) return 2;
    if (bridge) {
        QCoreApplication client(argc,argv);
        return argc==3 ? sdrx::McpServer::bridge(client.arguments()[2]) : 2;
    }
    if (argc>1 && std::strcmp(argv[1],"--audio-bench")==0) {
        QCoreApplication batch(argc,argv);
        batch.setApplicationVersion(QStringLiteral(SDRX_VERSION));
        const auto args=batch.arguments();
        return args.size()==4 ? sdrx::runAudioBenchmark(args[2],args[3]) : 2;
    }
    if (argc == 5 && std::strcmp(argv[1], "--plugin-worker") == 0) {
        QCoreApplication worker(argc, argv);
        const auto args = worker.arguments();
        return sdrx::PluginWorker::serve(args[2], args[3], args[4]);
    }
    bool headless = false;
    for (int i = 1; i < argc; ++i) if (std::strcmp(argv[i], "--headless") == 0) headless = true;
    const bool benchmark=argc>1 && std::strcmp(argv[1],"--rx-bench")==0;
    if ((mcp || headless || benchmark) && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication application(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("SDRX"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("sdrx.local"));
    QCoreApplication::setApplicationName(QStringLiteral("SDRX"));
    QCoreApplication::setApplicationVersion(QStringLiteral(SDRX_VERSION));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/brand/crest.svg")));

#if defined(_WIN32) && SDRX_HAS_SOAPY
    // Flat Windows installs keep the optional module next to the executable's dependencies.
    const QDir modules(QCoreApplication::applicationDirPath() + QStringLiteral("/lib/SoapySDR/modules" SOAPY_SDR_ABI_VERSION));
    const QString rtlModule = QStringLiteral("rtlsdrSupport.dll");
    if (modules.exists(rtlModule)) {
        const auto known = SoapySDR::listModules();
        const bool found = std::any_of(known.begin(), known.end(), [&](const std::string& p) {
            return QFileInfo(QString::fromStdString(p)).fileName().compare(rtlModule, Qt::CaseInsensitive) == 0;
        });
        if (!found) {
            auto paths = qEnvironmentVariable("SOAPY_SDR_PLUGIN_PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
            paths.append(modules.absolutePath());
            qputenv("SOAPY_SDR_PLUGIN_PATH", paths.join(QDir::listSeparator()).toLocal8Bit());
        }
    }
#endif
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    const auto arguments = QCoreApplication::arguments();
    const int mcpAccess=arguments.contains("--mcp-read-only") ? 0 : arguments.contains("--mcp-physical") ? 2 : 1;
    if ((arguments.contains("--mcp") && !mcp) || (mcp && (headless || arguments.contains("--mcp-listen") ||
        arguments.contains("--self-test") || arguments.contains("--smoke-test"))) ||
        (arguments.contains("--mcp-read-only") && arguments.contains("--mcp-physical"))) return 2;
    if (benchmark) return arguments.size()==4 ? sdrx::runReceiverBenchmark(arguments[2],arguments[3]) : 2;
    const auto optionValue = [&arguments](const QString& name) {
        const auto index = arguments.indexOf(name);
        return index >= 0 && index + 1 < arguments.size() ? arguments[index + 1] : QString{};
    };
    const bool selfTest = arguments.contains(QStringLiteral("--self-test"));
    const QString smokeDirectory = optionValue(QStringLiteral("--smoke-test"));
    if (!smokeDirectory.isEmpty() && !QDir().mkpath(smokeDirectory)) return 2;
    QString configDirectory = optionValue(QStringLiteral("--config-dir"));
    std::unique_ptr<QTemporaryDir> testProfile;
    if (!smokeDirectory.isEmpty() && std::any_of(arguments.cbegin(),arguments.cend(),[](const auto& a) {
            return a=="--verify-event-archive" || a=="--verify-geo-session" || a.startsWith("--verify-mission");
        })) {
        testProfile=std::make_unique<QTemporaryDir>();
        if (!testProfile->isValid()) return 2;
        configDirectory=testProfile->path();
    }
    if (configDirectory.isEmpty() && !smokeDirectory.isEmpty())
        configDirectory = QDir(smokeDirectory).filePath(QStringLiteral("profile"));
    if (configDirectory.isEmpty() && selfTest)
        configDirectory = QDir(QDir::tempPath()).filePath(QStringLiteral("sdrx-controller-%1").arg(QCoreApplication::applicationPid()));
    if (configDirectory.isEmpty()) {
        configDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        if (mcp) configDirectory=QDir(configDirectory).filePath("mcp");
    }
    const QString dataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QString logDirectory = QDir(!mcp && optionValue(QStringLiteral("--config-dir")).isEmpty() && smokeDirectory.isEmpty() && !selfTest
                                         ? dataDirectory : configDirectory).filePath(QStringLiteral("logs"));
    if (!QDir().mkpath(configDirectory)) return 2;
    // One scheduler owns a profile. Other MCP clients can attach to the
    // running instance, or use a separate profile for another receiver.
    QLockFile profileLock(QDir(configDirectory).filePath("receiver.lock"));
    profileLock.setStaleLockTime(0);
    if (!profileLock.tryLock()) {
        std::fprintf(stderr,"SDRX profile in use or not writable. Use --mcp-connect or another --config-dir.\n");
        return 2;
    }

    const bool verbose = QCoreApplication::arguments().contains(QStringLiteral("--verbose"));
    sdrx::Log::init(std::filesystem::path(logDirectory.toStdWString()), verbose);
    spdlog::info("SDRX starting on {} {}", QSysInfo::prettyProductName().toStdString(), QSysInfo::currentCpuArchitecture().toStdString());
    if (mcp) {
        int result=0;
        {
            sdrx::AppController receiver(configDirectory,logDirectory,nullptr,false,mcpAccess==0);
            result=static_cast<sdrx::McpServer*>(receiver.mcp())->serveStdio(mcpAccess);
        }
        sdrx::Log::shutdown();
        return result;
    }

    const auto optionInt = [&](const QString& key, int fallback) {
        if (!arguments.contains(key)) return fallback;
        bool ok; const int value = optionValue(key).toInt(&ok); return ok ? value : -1;
    };
    const int wsPort = optionInt("--ws-port", 0), grpcPort = optionInt("--grpc-port", 0);
    const int rtlPort=optionInt("--rtl-server-port",0);
    const auto rtlBind=arguments.contains("--rtl-server-bind") ? optionValue("--rtl-server-bind") : QStringLiteral("127.0.0.1");
    const auto sharedKey = optionValue("--iq-shm");
    if (arguments.contains("--iq-shm") && sharedKey.isEmpty()) { spdlog::error("Missing --iq-shm key"); return 2; }
    if (headless) {
        const int result = runHeadless(application, configDirectory, logDirectory,
                                       optionInt("--rigctl-port", 4532), optionInt("--duration", 0), wsPort, grpcPort, rtlPort, rtlBind, sharedKey);
        sdrx::Log::shutdown(); return result;
    }
    if (selfTest) {
        const int result = sdrx::runControllerChecks(configDirectory);
        sdrx::Log::shutdown();
        return result;
    }
    if (!smokeDirectory.isEmpty()) {
        sdrx::AppConfig testConfig;
        testConfig.demo_index = 6;
        testConfig.source.demo_mode = "multisignal";
        testConfig.audio.muted = true;
        testConfig.recording_directory = QDir(smokeDirectory).absoluteFilePath("recordings").toStdString();
        std::string error;
        testConfig.save(std::filesystem::path(QDir(configDirectory).absoluteFilePath("config.toml").toStdWString()), &error);
    }

    int exitCode = 0;
    {
        sdrx::Theme theme;
        sdrx::AppController controller(configDirectory, logDirectory);
        if (arguments.contains("--mcp-listen") &&
            !static_cast<sdrx::McpServer*>(controller.mcp())->listen(optionValue("--mcp-listen"),mcpAccess)) {
            spdlog::error("Cannot open the requested local MCP interface");return 2;
        }
        if (!sharedKey.isNull()) {
            std::string detail;
            controller.broadcast()->sharedIq = sdrx::SharedIq::create(sharedKey.toStdString(), detail);
            if (!controller.broadcast()->sharedIq) { spdlog::error("{}", detail); return 2; }
        }
        sdrx::RemoteControl api(controller);
        QString apiError;
        if (!api.start(wsPort, grpcPort, apiError,rtlPort,rtlBind)) { spdlog::error("{}", apiError.toStdString()); return 2; }
        const auto applyFont = [&theme] { QGuiApplication::setFont(QFont(theme.fontSans(), 10)); };
        QObject::connect(&theme, &sdrx::Theme::fontChanged, &application, applyFont);
        const auto refreshTheme = [&] {
            const auto display = controller.settings();
            theme.setAppearance(display.value("display.theme").toInt(), QColor(display.value("display.accent_color").toString()));
            theme.setUiScale(controller.uiScale());
            theme.setFontFamily(controller.uiFontFamily());
        };
        refreshTheme();
        applyFont();
        QObject::connect(&controller, &sdrx::AppController::displayChanged, &theme, refreshTheme);
        qmlRegisterSingletonInstance("SDRX", 1, 0, "Theme", &theme);
        qmlRegisterType<sdrx::ProgrammeGuide>("SDRX", 1, 0, "ProgrammeGuide");
        qmlRegisterType<sdrx::EarthSurface>("SDRX", 1, 0, "EarthSurface");
        qmlRegisterType<sdrx::SpectrumItem>("SDRX", 1, 0, "SpectrumItem");
        qmlRegisterType<sdrx::ScfPlot>("SDRX", 1, 0, "ScfPlot");
        qmlRegisterType<sdrx::AudioPlot>("SDRX", 1, 0, "AudioPlot");
        qmlRegisterType<sdrx::NetworkCheck>("SDRX", 1, 0, "NetworkCheck");
        qmlRegisterType<sdrx::PairAnalyzer>("SDRX", 1, 0, "PairAnalyzer");

        sdrx::ReleaseCheck releases;
        qmlRegisterSingletonInstance("SDRX", 1, 0, "ReleaseCheck", &releases);
        QTranslator english;
        if (!english.load(":/i18n/sdrx_en.qm")) spdlog::error("Cannot load the bundled English catalog");
        bool hasQmlWarnings = false;
        QQmlApplicationEngine engine;
        const auto applyLanguage = [&] {
            const bool en = controller.uiLanguage() == "en";
            if (en) QCoreApplication::installTranslator(&english);
            else QCoreApplication::removeTranslator(&english);
            QLocale::setDefault(QLocale(en ? "en_US" : "zh_CN"));
            engine.setUiLanguage(en ? "en" : "zh_CN");
            engine.retranslate();
        };
        applyLanguage();
        QObject::connect(&controller, &sdrx::AppController::languageChanged, &engine, applyLanguage);
        sdrx::ReceiverWindows receivers(engine, controller, configDirectory);
        engine.rootContext()->setContextProperty("receiverSlot", 1);
        engine.rootContext()->setContextProperty(QStringLiteral("app"), &controller);
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine, [&hasQmlWarnings](const QList<QQmlError>& warnings) {
            if (!warnings.isEmpty()) hasQmlWarnings = true;
            for (const auto& warning : warnings) spdlog::warn("QML: {}", warning.toString().toStdString());
        });

        QObject::connect(
            &engine, &QQmlApplicationEngine::objectCreationFailed, &application,
            []() { QCoreApplication::exit(1); }, Qt::QueuedConnection);

        engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
        if (engine.rootObjects().isEmpty()) {
            spdlog::critical("Failed to load QML root object");
            exitCode = 1;
        } else {
            if (!smokeDirectory.isEmpty()) {
                auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().front());
                if (window && arguments.contains("--measure-receivers"))
                    sdrx::scheduleReceiverBench(controller,receivers,smokeDirectory);
                else if (window) sdrx::scheduleUiSmoke(&controller, window, smokeDirectory);
            }
            exitCode = application.exec();
            if (!smokeDirectory.isEmpty() && hasQmlWarnings) exitCode = 2;
            controller.stop();
            controller.saveNow();
        }
    }

    sdrx::Log::shutdown();
    return exitCode;
}
