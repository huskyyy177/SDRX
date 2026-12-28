#include "app/GeoService.h"
#include "app/McpServer.h"
#include <QProcess>
#include <QXmlStreamReader>
#include "geo/OrbitCatalog.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QBuffer>
#include "app/SmokeTest.h"

#include "app/AppController.h"
#include "app/AudioAnalyzerModel.h"
#include "audio/AudioClip.h"
#include "app/SpectrumMonitor.h"
#include "app/PairAnalyzer.h"
#include "app/NetworkCheck.h"
#include "app/ReleaseCheck.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include "ui/AudioPlot.h"
#include "app/AppControllerUtils.h"
#include "app/SelfTestSoapy.h"
#include "app/RigControl.h"
#include "core/NetworkIqSource.h"
#include "core/SourceCatalog.h"
#include "core/RtlTcpSource.h"
#include "ui/Theme.h"
#include "ui/SpectrumItem.h"
#include "ui/EarthSurface.h"
#include "app/StationInstruments.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QImage>
#include <QJsonArray>
#include <QJSValue>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPointer>
#include <QMouseEvent>
#include <QNetworkProxy>
#include <QWheelEvent>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QSaveFile>
#include <QSet>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QUrl>
#include <QtEndian>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <exception>
#include <thread>
#include <functional>
#include <limits>
#include <random>
#include <memory>
#include <stdexcept>
#include <vector>

namespace sdrx {
// Offline release fixtures exercise the same asynchronous callbacks as a
// manual check without contacting any host or changing application settings.
struct ReleaseCheckTest {
    struct Reply final : QNetworkReply {
        QByteArray bytes;
        qint64 pos=0;
        Reply(QNetworkAccessManager::Operation operation,const QNetworkRequest& req,int status,QByteArray body,QUrl redirect,QObject* parent)
            :QNetworkReply(parent),bytes(std::move(body)) {
            setRequest(req);setUrl(req.url());setOperation(operation);
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute,status);
            if (!redirect.isEmpty()) setAttribute(QNetworkRequest::RedirectionTargetAttribute,redirect);
            open(QIODevice::ReadOnly);
            QTimer::singleShot(10,this,[this] {
                if (isFinished()) return;
                emit readyRead();
                if (isFinished()) return;
                setFinished(true);
                emit finished();
            });
        }
        void abort() override {setFinished(true);}
        qint64 bytesAvailable() const override {return bytes.size()-pos+QNetworkReply::bytesAvailable();}
        qint64 readData(char* output,qint64 size) override {
            const auto count=std::min(size,qint64(bytes.size())-pos);
            if (count<=0) return -1;
            std::copy_n(bytes.constData()+pos,count,output);
            pos+=count;return count;
        }
    };
    struct Client final : QNetworkAccessManager {
        int status=200,requests=0;
        QByteArray body;
        QUrl redirect;
        bool valid=true;
        QNetworkReply* createRequest(Operation op,const QNetworkRequest& req,QIODevice* data) override {
            const bool head=op==HeadOperation;
            valid&=!data && req.url()==QUrl(head ? "https://github.com/huskyyy177/SDRX/releases/latest" :
                "https://api.github.com/repos/huskyyy177/SDRX/releases/latest") && (head || op==GetOperation);
            ++requests;
            return new Reply(op,req,head ? 302 : status,head ? QByteArray{} : body,head ? redirect : QUrl{},this);
        }
    };
    static Client* inject(ReleaseCheck* r) {
        auto client=std::make_unique<Client>();
        auto* result=client.get();
        r->network_=std::move(client);
        return result;
    }
};
struct ControllerTestAccess {
    static bool preset(AppController& c,double hz,const std::string& mode,double width) {return c.applyActivePreset(hz,mode,width);}
    static void tick(AppController& c,qint64 ms) { c.dailyTickAt(ms); }
    static qint64 coincide(AppController& c) {
        c.dailyTimer_.stop();
        auto& r=c.config_.recording;
        for (auto& j:r.jobs) if (j.id==r.daily_id) {j.startMs=r.once_start_ms; j.endMs=j.startMs+1000LL*r.daily_seconds;}
        return r.once_start_ms;
    }
    static void scheduleYesterday(AppController& c,QDate day) {
        c.dailyTimer_.stop();
        auto& r=c.config_.recording;
        r.daily_minute=1439; r.daily_seconds=180; r.daily_days=127;
        for (auto& j:r.jobs) if (j.id==r.daily_id) {
            j.startMs=QDateTime(day.addDays(-2),QTime(23,59)).toMSecsSinceEpoch();
            j.endMs=j.startMs+180000;
        }
    }
    static qint64 deadline(const AppController& c) { return c.daily_ ? c.daily_->deadlineMs : 0; }
    static void expirePtt(AppController& c) { c.remotePttDeadline_=std::chrono::steady_clock::now(); }
    static bool keyDown(const AppController& c) { return c.cwKey_->load(); }
};
namespace {

struct CheckFailure : std::runtime_error {
    QJsonObject details;
    CheckFailure(const QString& message, QJsonObject context)
        : std::runtime_error(message.toStdString()), details(std::move(context)) {}
};

void require(bool condition, const QString& detail) {
    if (!condition) {
        throw std::runtime_error(detail.toStdString());
    }
}

bool near(double value, double expected, double tolerance = 0.5) {
    return std::isfinite(value) && std::abs(value - expected) <= tolerance;
}

void writeBytes(const QString& path, const QByteArray& contents) {
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly), QStringLiteral("Cannot open %1: %2").arg(path, file.errorString()));
    require(file.write(contents) == contents.size(), QStringLiteral("Cannot write %1").arg(path));
    require(file.commit(), QStringLiteral("Cannot commit %1: %2").arg(path, file.errorString()));
}

QByteArray readBytes(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), QStringLiteral("Cannot read %1: %2").arg(path, file.errorString()));
    return file.readAll();
}

struct Report {
    QJsonArray cases;
    int failed = 0;

    template<class Action>
    void run(const QString& name, Action&& action,
             QJsonObject metadata = {}) {
        QElapsedTimer elapsed;
        elapsed.start();
        QJsonObject result = std::move(metadata);
        result.insert("name", name);
        try {
            result.insert("details", action());
            result.insert("passed", true);
        } catch (const CheckFailure& exception) {
            ++failed;
            result.insert("passed", false);
            result.insert("error", QString::fromUtf8(exception.what()));
            result.insert("details", exception.details);
        } catch (const std::exception& exception) {
            ++failed;
            result.insert("passed", false);
            result.insert("error", QString::fromUtf8(exception.what()));
        } catch (...) {
            ++failed;
            result.insert("passed", false);
            result.insert("error", "Unknown exception");
        }
        if (!result.value("passed").toBool()) {
            // Expose the failed step to CTest even when only the CI console
            // is available. Keep the full diagnostics in the JSON report.
            std::fprintf(stderr, "SDRX check failed [%s] %s\n", qUtf8Printable(name),
                         qUtf8Printable(result.value("error").toString()));
        }
        result.insert("elapsed_ms", static_cast<double>(elapsed.elapsed()));
        cases.append(result);
    }

    QJsonObject json(const QString& kind) const {
        return {{"kind", kind}, {"created_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                {"passed", failed == 0}, {"failed_cases", failed}, {"case_count", cases.size()},
                {"cases", cases}};
    }
};

QString createProfile(const QString& root, const QString& name) {
    const QString path = QDir(root).filePath(name);
    require(QDir().mkpath(path), QStringLiteral("Cannot create profile %1").arg(path));
    return path;
}

QString logsFor(const QString& profile) {
    return QDir(profile).filePath("logs");
}

QJsonObject controllerState(const AppController& controller) {
    return {{"source_index", controller.sourceIndex()}, {"source_name", controller.sourceName()},
            {"demo_index", controller.demoIndex()}, {"center_hz", controller.centerFrequency()},
            {"tuned_hz", controller.tunedFrequency()}, {"offset_hz", controller.tunedOffset()},
            {"mode", controller.demodModes().value(controller.demodIndex())},
            {"bandwidth_hz", controller.bandwidthHz()}, {"sample_rate", controller.sampleRate()},
            {"zoom", controller.zoom()}, {"view_offset_hz", controller.viewOffset()},
            {"peak_hold", controller.peakHold()}, {"muted", controller.muted()},
            {"running", controller.running()}, {"fft_fps", controller.fftFps()},
            {"dsp_load_percent", controller.dspLoad()}, {"fft_load_percent", controller.fftLoad()},
            {"dropped_samples", controller.droppedSamples()},
            {"audio_underruns", controller.audioUnderruns()},
            {"audio_error", controller.audioError()}, {"bookmarks", controller.bookmarks().size()}};
}

void addDemoBookmarks(AppController& controller) {
    struct Memory { const char* mode; double offset; const char* name; };
    const Memory memories[] = {
        {"NFM", 25000.0, "NFM · 100.025"}, {"AM", -50000.0, "AM · 99.950"},
        {"USB", 65000.0, "USB · 100.065"}, {"CW", -90000.0, "CW · 99.910"}
    };
    for (const auto& memory : memories) {
        controller.selectMode(QString::fromLatin1(memory.mode));
        controller.setTunedOffset(memory.offset);
        controller.addBookmark(QString::fromUtf8(memory.name));
    }
    controller.selectMode("NFM");
    controller.setTunedOffset(25000.0);
}

struct UiSmokeState;
using UiAction = std::function<QJsonObject(UiSmokeState&)>;

struct UiStep {
    int delayMs;
    QString name;
    UiAction action;
    std::function<bool(UiSmokeState&)> ready;
    int readyTimeoutMs = 0;
};

struct UiSmokeState {
    QPointer<AppController> controller;
    QPointer<QQuickWindow> window;
    QPointer<QTcpServer> rtlServer;
    QString directory;
    QString audioPath;
    QString iqPath;
    QElapsedTimer elapsed;
    Report report;
    QJsonArray errors;
    QJsonArray captures;
    QJsonArray operationTimings;
    std::vector<UiStep> steps;
    std::size_t nextStep = 0;
    std::atomic<quint64> renderedFrames{0};
    quint64 layoutFrameBaseline = 0;
    quint64 sourceFrameBaseline = 0;
    quint64 positiveSpectrumStats = 0;
    quint64 spectrumStatsSamples = 0;
    int sourceGeneration = 0;
    qint64 sourceStartedMs = 0;
    QString sourceLabel;
    QString expectedErrorContext;
    int unexpectedErrors = 0;
    qint64 lastExpectedErrorMs = -1;
    bool audioRecordingStarted = false;
    bool iqRecordingStarted = false;
    bool bandPlanUiTestStarted = false;
    QVariantMap originalSettings;
    QVariantMap rateTestSettings;
    double rateTestTunedOffset = 0.0;
    bool rateTestRunning = false;
    int originalSettingFontPixels = 0;
    QString automaticUiFont;
    QString selectedUiFont;
    QString originalNumericFont;
};

struct ExpectedErrorScope {
    UiSmokeState& state;
    QString previous;
    ExpectedErrorScope(UiSmokeState& s, const QString& context)
        : state(s), previous(s.expectedErrorContext) { state.expectedErrorContext = context; }
    ~ExpectedErrorScope() { state.expectedErrorContext = previous; }
};

void finishUiSmoke(const std::shared_ptr<UiSmokeState>& state) {
    auto result = state->report.json("ui-smoke-test");
    result.insert("captures", state->captures);
    result.insert("application_messages", state->errors);
    result.insert("unexpected_application_errors", state->unexpectedErrors);
    result.insert("operation_timings", state->operationTimings);
    result.insert("elapsed_ms", static_cast<double>(state->elapsed.elapsed()));
    result.insert("rendered_frames", static_cast<double>(state->renderedFrames.load()));
    result.insert("schedule", "relative delays after each completed action");
    try {
        writeBytes(QDir(state->directory).filePath("ui-report.json"), QJsonDocument(result).toJson());
    } catch (...) {
        QCoreApplication::exit(2);
        return;
    }
    QCoreApplication::exit(state->report.failed == 0 ? 0 : 2);
}

void scheduleNext(const std::shared_ptr<UiSmokeState>& state);

void executeUiStep(const std::shared_ptr<UiSmokeState>& state, const UiStep& step, qint64 queuedAt) {
    const qint64 actualDelay = state->elapsed.elapsed() - queuedAt;
    if (state->controller && state->window && step.ready
        && !step.ready(*state) && actualDelay < step.delayMs + step.readyTimeoutMs) {
        QTimer::singleShot(25, Qt::PreciseTimer, QCoreApplication::instance(), [state, step, queuedAt] {
            executeUiStep(state, step, queuedAt);
        });
        return;
    }
    state->report.run(step.name, [&] {
        require(state->controller && state->window, "Controller or QML window was destroyed");
        return step.action(*state);
    }, {{"start_elapsed_ms", static_cast<double>(state->elapsed.elapsed())},
        {"requested_delay_ms", step.delayMs}, {"actual_delay_ms", static_cast<double>(actualDelay)},
        {"waited_for_condition", static_cast<bool>(step.ready)}, {"condition_timeout_ms", step.readyTimeoutMs}});
    // Register the next wait only after this action returns. A slow operation
    // cannot consume the settling/recording time of subsequent steps.
    scheduleNext(state);
}

void scheduleNext(const std::shared_ptr<UiSmokeState>& state) {
    if (state->nextStep >= state->steps.size()) {
        finishUiSmoke(state);
        return;
    }
    const UiStep step = state->steps.at(state->nextStep++);
    const qint64 queuedAt = state->elapsed.elapsed();
    QTimer::singleShot(step.delayMs, Qt::PreciseTimer, QCoreApplication::instance(), [state, step, queuedAt] {
        executeUiStep(state, step, queuedAt);
    });
}

QJsonObject timedUiCall(UiSmokeState& state, const QString& operation,
                        const std::function<void()>& action) {
    QElapsedTimer timer;
    timer.start();
    std::exception_ptr actionFailure;
    try { action(); } catch (...) { actionFailure = std::current_exception(); }
    const qint64 milliseconds = timer.elapsed();
    QJsonObject result{{"operation", operation}, {"elapsed_ms", static_cast<double>(milliseconds)},
                       {"maximum_ms", 500}, {"action_completed", !actionFailure},
                       {"passed", !actionFailure && milliseconds <= 500}};
    state.operationTimings.append(result);
    if (actionFailure) std::rethrow_exception(actionFailure);
    if (milliseconds > 500) {
        throw CheckFailure(QStringLiteral("%1 blocked the UI for %2 ms (limit 500 ms)")
                           .arg(operation).arg(milliseconds), result);
    }
    return result;
}

void markSource(UiSmokeState& state, const QString& label) {
    ++state.sourceGeneration;
    state.sourceLabel = label;
    state.sourceStartedMs = state.elapsed.elapsed();
    state.sourceFrameBaseline = state.renderedFrames.load();
    state.positiveSpectrumStats = 0;
    state.spectrumStatsSamples = 0;
}

QJsonObject spectrumEvidence(UiSmokeState& state) {
    const auto frames = state.renderedFrames.load() - state.sourceFrameBaseline;
    const auto& controller = *state.controller;
    QJsonObject result{{"source_generation", state.sourceGeneration}, {"source", state.sourceLabel},
                       {"observation_ms", static_cast<double>(state.elapsed.elapsed() - state.sourceStartedMs)},
                       {"rendered_frames_since_source", static_cast<double>(frames)},
                       {"stats_samples_since_source", static_cast<double>(state.spectrumStatsSamples)},
                       {"positive_fft_stats_since_source", static_cast<double>(state.positiveSpectrumStats)},
                       {"fft_fps", controller.fftFps()}};
    if (!controller.running() || !std::isfinite(controller.fftFps()) || controller.fftFps() <= 0.0
        || state.positiveSpectrumStats < 2 || frames < 3) {
        throw CheckFailure("Source did not produce sustained FFT statistics and rendered frames", result);
    }
    return result;
}

void resizeWindow(UiSmokeState& state, int width, int height) {
    state.layoutFrameBaseline = state.renderedFrames.load();
    state.window->resize(width, height);
    state.window->requestUpdate();
}

QObject* findUiObject(QObject* root, const QString& name) {
    // Repeater delegates belong to the visual item tree, which need not match
    // QObject ownership. Popups also reparent their visible content to Overlay.
    // Walk both trees so the checks operate on the actual displayed controls.
    std::vector<QObject*> pending{root};
    QSet<QObject*> visited;
    while (!pending.empty()) {
        auto* object = pending.back();
        pending.pop_back();
        if (!object || visited.contains(object)) continue;
        visited.insert(object);
        if (object->objectName() == name) return object;
        for (auto* child : object->children()) pending.push_back(child);
        if (auto* window = qobject_cast<QQuickWindow*>(object)) pending.push_back(window->contentItem());
        if (auto* item = qobject_cast<QQuickItem*>(object)) {
            for (auto* child : item->childItems()) pending.push_back(child);
        }
    }
    return nullptr;
}

QObject* uiObject(UiSmokeState& state, const char* name) {
    auto* object = findUiObject(state.window.data(), QString::fromLatin1(name));
    require(object != nullptr, QStringLiteral("Required QML object is missing: %1").arg(QString::fromLatin1(name)));
    return object;
}

QQuickWindow* uiWindow(UiSmokeState& state, const char* name) {
    auto* window = qobject_cast<QQuickWindow*>(uiObject(state, name));
    require(window && window->isVisible(), QStringLiteral("Missing desktop window: %1").arg(name));
    return window;
}

// Verify the actual displayed raster, including switching layers on a frozen
// frame. A correct CSV and an otherwise valid screenshot can hide an empty plot.
QJsonObject captureScf(UiSmokeState& state, bool coherence) {
    auto* item=qobject_cast<QQuickItem*>(uiObject(state,"scfHeatmap"));
    auto* window=uiWindow(state,"signalToolsDialog");
    const QString layer=coherence ? "coherence" : "density";
    require(item && item->isVisible() && item->window()==window && item->property("layerName")==layer,
            "Wrong or hidden cyclic spectrum layer");
    const auto source=state.controller->probeFrame()["scf"].toMap().value(layer).value<QImage>();
    const auto image=window->grabWindow();
    require(!source.isNull() && image.save(QDir(state.directory).filePath(coherence ? "coherence.png" : "scf.png")),
            "Missing cyclic spectrum image");
    const auto rect=item->mapRectToScene(item->boundingRect());
    QSet<QRgb> colors;
    int compared=0,matched=0;
    for (int y=1;y<source.height()-1;y+=2) for (int x=1;x<source.width()-1;x+=2) {
        const auto expected=source.pixel(x,y);
        if (!qAlpha(expected)) continue;
        const int px=int((rect.x()+rect.width()*(x+.5)/source.width())*image.width()/window->width());
        const int py=int((rect.y()+rect.height()*(y+.5)/source.height())*image.height()/window->height());
        if (!image.valid(px,py)) continue;
        const auto actual=image.pixel(px,py);
        colors.insert(actual);
        ++compared;
        if (actual==expected) ++matched;
    }
    QJsonObject result{{"layer",layer},{"colors",int(colors.size())},{"sampled",compared},{"matched",matched}};
    if (compared<128 || colors.size()<12 || matched<compared*.80)
        throw CheckFailure("Cyclic spectrum is blank, stale or misaligned",result);
    return result;
}

QQuickWindow* audioWindow(UiSmokeState& state) {
    auto* panel = qobject_cast<QQuickItem*>(uiObject(state, "audioAnalyzerWorkspace"));
    require(panel && panel->isVisible() && panel->window() && panel->window()->isVisible(), "Detached audio workspace");
    return panel->window();
}

// The offscreen Windows platform has no native swapchain to screen-grab.
// Render the requested item into its own texture and wait for readback.
QImage grabAudioScene(QQuickItem* content) {
    require(content && content->window(),"Detached audio scene");
    const auto request=content->grabToImage();
    require(bool(request),"Cannot allocate audio scene readback");
    QEventLoop loop;
    QObject::connect(request.data(),&QQuickItemGrabResult::ready,&loop,&QEventLoop::quit);
    QTimer::singleShot(3000,&loop,&QEventLoop::quit);
    loop.exec();
    const auto image=request->image();
    require(!image.isNull(),"Timed out reading the audio scene texture");
    return image;
}

void sendMouse(QQuickWindow* window, QEvent::Type type, QPointF scene) {
    const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent event(type, scene, scene, window->mapToGlobal(scene.toPoint()), button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &event);
}
void clickPoint(QQuickItem* item, QPointF local) {
    require(item && item->window(), "Cannot click a detached control");
    const auto scene = item->mapToScene(local);
    auto* window = item->window();
    sendMouse(window, QEvent::MouseButtonPress, scene);
    sendMouse(window, QEvent::MouseButtonRelease, scene);
}

void invokeUi(QObject* object, const char* method) {
    require(QMetaObject::invokeMethod(object, method, Qt::DirectConnection),
            QStringLiteral("Cannot invoke QML method %1 on %2").arg(QString::fromLatin1(method), object->objectName()));
}

void activateCombo(UiSmokeState& state, const char* name, int index) {
    auto* combo = uiObject(state, name);
    require(combo->property("visible").toBool() && combo->property("enabled").toBool(),
            QStringLiteral("Combo box is unavailable: %1").arg(QString::fromLatin1(name)));
    require(combo->setProperty("currentIndex", index)
                && QMetaObject::invokeMethod(combo, "activated", Qt::DirectConnection, Q_ARG(int, index)),
            QStringLiteral("Failed to activate combo box: %1").arg(QString::fromLatin1(name)));
}

int choiceIndex(std::string_view id) {
    const auto* choice = findSourceChoice(id);
    require(choice != nullptr, "Unknown test source");
    return static_cast<int>(choice - kSourceChoices);
}

QJsonObject frequencyControlEvidence(UiSmokeState& state) {
    auto& c = *state.controller;
    QJsonObject evidence{{"sample_rate", c.sampleRate()}, {"zoom", c.zoom()}, {"max_bandwidth_hz", c.maxBandwidthHz()}};
    const auto check = [&](const char* field, const char* label, double expected) {
        auto* control = uiObject(state, field);
        const double actual = control->property("value").toDouble();
        evidence.insert(QString::fromLatin1(label), QJsonObject{{"actual", actual}, {"expected", expected},
                        {"minimum", control->property("from").toDouble()}, {"maximum", control->property("to").toDouble()}});
        if (!near(actual, expected))
            throw CheckFailure(QStringLiteral("Frequency control %1 shows %2 Hz instead of the receiver's %3 Hz")
                               .arg(label).arg(actual, 0, 'f', 0).arg(expected, 0, 'f', 0), evidence);
    };
    check("spectrumSpanInput", "spectrumSpanInput", std::round(c.sampleRate() / c.zoom()));
    const int previousVfo = c.activeVfo();
    try {
        invokeUi(uiObject(state, "selectVfoA"), "clicked");
        check("bandwidthInput", "bandwidthA", std::round(c.bandwidthHz()));
        if (c.settings().value("secondary.enabled").toBool()) {
            invokeUi(uiObject(state, "selectVfoB"), "clicked");
            require(c.activeVfo() == 1, "Toolbar did not select VFO B");
            check("bandwidthInput", "bandwidthB", std::round(c.activeBandwidth()));
        }
    } catch (...) {
        c.setActiveVfo(previousVfo);
        throw;
    }
    c.setActiveVfo(previousVfo);
    return evidence;
}

QJsonObject capture(UiSmokeState& state, const QString& filename,
                    int logicalWidth = 1440, int logicalHeight = 900, bool expectSpectrum = true,
                    QQuickWindow* target = nullptr) {
    auto* window = target ? target : state.window.data();
    require(window != nullptr, "QML window is unavailable");
    QJsonObject evidence;
    if (expectSpectrum) evidence = spectrumEvidence(state);
    const bool exposedBeforeGrab = window->isExposed();
    const QImage image = window->grabWindow();
    require(!image.isNull() && image.width() > 0 && image.height() > 0,
            QStringLiteral("Window grab returned an empty image for %1").arg(filename));
    const QString path = QDir(state.directory).filePath(filename);
    require(image.save(path, "PNG"), QStringLiteral("Cannot save screenshot %1").arg(path));
    QJsonObject snapshot = controllerState(*state.controller);
    snapshot.insert("file", filename);
    snapshot.insert("elapsed_ms", static_cast<double>(state.elapsed.elapsed()));
    snapshot.insert("pixel_width", image.width());
    snapshot.insert("pixel_height", image.height());
    snapshot.insert("logical_width", window->width());
    snapshot.insert("logical_height", window->height());
    snapshot.insert("device_pixel_ratio", window->devicePixelRatio());
    snapshot.insert("image_device_pixel_ratio", image.devicePixelRatio());
    snapshot.insert("expected_logical_width", logicalWidth);
    snapshot.insert("expected_logical_height", logicalHeight);
    const int expectedWidth = qRound(logicalWidth * window->devicePixelRatio());
    const int expectedHeight = qRound(logicalHeight * window->devicePixelRatio());
    snapshot.insert("expected_pixel_width", expectedWidth);
    snapshot.insert("expected_pixel_height", expectedHeight);
    snapshot.insert("visible", window->isVisible());
    snapshot.insert("exposed", exposedBeforeGrab);
    snapshot.insert("frames_since_resize", static_cast<double>(state.renderedFrames.load() - state.layoutFrameBaseline));
    if (expectSpectrum) snapshot.insert("spectrum_evidence", evidence);
    const bool dimensionsMatch = window->width() == logicalWidth && window->height() == logicalHeight
        && image.width() == expectedWidth && image.height() == expectedHeight;
    snapshot.insert("dimensions_match", dimensionsMatch);
    state.captures.append(snapshot);
    if (!dimensionsMatch || !window->isVisible() || !exposedBeforeGrab
        || state.renderedFrames.load() - state.layoutFrameBaseline < 2) {
        throw CheckFailure("Screenshot dimensions, exposure or post-resize rendered frames are incorrect", snapshot);
    }
    return snapshot;
}

QJsonObject inspectRecording(const QString& path, int expectedChannels) {
    const QFileInfo info(path);
    QJsonObject result{{"path", info.absoluteFilePath()}, {"bytes", static_cast<double>(info.size())},
                       {"expected_channels", expectedChannels}, {"minimum_seconds", 0.5}};
    QJsonArray chunks;
    const auto check = [&](bool condition, const QString& message) {
        if (!condition) {
            auto details = result;
            details.insert("chunks", chunks);
            throw CheckFailure(message, details);
        }
    };
    check(info.isFile() && info.size() >= 12, "Recording is missing or has no complete RIFF header");
    QFile file(path);
    check(file.open(QIODevice::ReadOnly), QStringLiteral("Cannot read recording: %1").arg(file.errorString()));
    const QByteArray riff = file.read(12);
    check(riff.size() == 12 && riff.left(4) == "RIFF" && riff.mid(8, 4) == "WAVE", "Recording is not a RIFF WAV file");
    const auto u16 = [](const QByteArray& bytes, int offset) {
        return qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(bytes.constData() + offset));
    };
    const auto u32 = [](const QByteArray& bytes, int offset) {
        return qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(bytes.constData() + offset));
    };
    const qint64 riffEnd = 8 + static_cast<qint64>(u32(riff, 4));
    result.insert("riff_bytes", static_cast<double>(riffEnd));
    check(riffEnd >= 12 && riffEnd <= file.size(), "Declared RIFF length exceeds the actual recording");
    bool foundFormat = false, foundData = false, foundFact = false;
    quint16 format = 0, channels = 0, blockAlign = 0, bits = 0;
    quint32 rate = 0, byteRate = 0, factFrames = 0;
    qint64 dataOffset = 0, dataBytes = 0, cursor = 12;
    while (cursor < riffEnd) {
        check(riffEnd - cursor >= 8 && file.seek(cursor), "Truncated WAV chunk header");
        const QByteArray header = file.read(8);
        check(header.size() == 8, "Cannot read WAV chunk header");
        const QByteArray id = header.left(4);
        const qint64 size = static_cast<qint64>(u32(header, 4));
        const qint64 payload = cursor + 8;
        chunks.append(QJsonObject{{"id", QString::fromLatin1(id)}, {"offset", static_cast<double>(cursor)},
                                  {"bytes", static_cast<double>(size)}});
        check(size <= riffEnd - payload, "Declared WAV chunk exceeds the RIFF or actual file length");
        const qint64 next = payload + size + (size & 1);
        check(next <= riffEnd, "WAV chunk is missing odd-length padding");
        if (id == "fmt ") {
            check(!foundFormat && size >= 16, "Missing, duplicate or incomplete WAV format chunk");
            const QByteArray fmt = file.read(16);
            check(fmt.size() == 16, "Cannot read WAV format chunk");
            format = u16(fmt, 0); channels = u16(fmt, 2); rate = u32(fmt, 4);
            byteRate = u32(fmt, 8); blockAlign = u16(fmt, 12); bits = u16(fmt, 14);
            foundFormat = true;
            result.insert("format_tag", format); result.insert("channels", channels);
            result.insert("sample_rate", static_cast<double>(rate)); result.insert("byte_rate", static_cast<double>(byteRate));
            result.insert("block_align", blockAlign); result.insert("bits_per_sample", bits);
        } else if (id == "data") {
            check(!foundData, "Recording contains duplicate data chunks");
            foundData = true; dataOffset = payload; dataBytes = size;
            result.insert("data_offset", static_cast<double>(dataOffset));
            result.insert("data_bytes", static_cast<double>(dataBytes));
        } else if (id == "fact") {
            check(!foundFact && size >= 4, "Invalid WAV fact chunk");
            const auto fact = file.read(4);
            check(fact.size() == 4, "Cannot read WAV fact chunk");
            foundFact = true; factFrames = u32(fact, 0);
            result.insert("fact_frames", static_cast<double>(factFrames));
        } else if (id == "sdrx" && size == 8) {
            const QByteArray frequency = file.read(8);
            check(frequency.size() == 8, "Cannot read IQ center-frequency metadata");
            const auto raw = qFromLittleEndian<quint64>(reinterpret_cast<const uchar*>(frequency.constData()));
            result.insert("center_frequency_hz", std::bit_cast<double>(raw));
        }
        cursor = next;
    }
    result.insert("chunks", chunks);
    check(foundFormat && foundData, "Recording is missing fmt or data chunks");
    check(format == 3 && bits == 32, "Recorder output is not IEEE float32 WAV");
    check(channels == expectedChannels, "Recording has an unexpected channel count");
    check(rate >= 1000 && rate <= 100000000, "Recording has an invalid sample rate");
    check(blockAlign == channels * sizeof(float)
              && static_cast<quint64>(byteRate) == static_cast<quint64>(rate) * blockAlign,
          "WAV block alignment or byte rate is inconsistent");
    check(dataBytes > 0 && dataBytes % blockAlign == 0, "Recording contains no complete sample frames");
    const qint64 frames = dataBytes / blockAlign;
    const double seconds = static_cast<double>(frames) / rate;
    result.insert("sample_frames", static_cast<double>(frames)); result.insert("seconds", seconds);
    check(seconds >= 0.5, "Recording contains less than 0.5 seconds of actual sample data");
    check(!foundFact || factFrames == frames, "WAV fact sample count does not match the data chunk");
    check(file.seek(dataOffset), "Cannot seek to recorded samples");
    quint64 samples = 0, nonFinite = 0, nonzero = 0;
    double squared = 0.0, peak = 0.0;
    qint64 remaining = dataBytes;
    while (remaining > 0) {
        const auto bytes = file.read(std::min<qint64>(remaining, 65536));
        check(!bytes.isEmpty() && bytes.size() % sizeof(float) == 0, "Recorded samples are truncated");
        remaining -= bytes.size();
        for (qsizetype offset = 0; offset < bytes.size(); offset += sizeof(float)) {
            const float sample = std::bit_cast<float>(u32(bytes, static_cast<int>(offset)));
            ++samples;
            if (!std::isfinite(sample)) { ++nonFinite; continue; }
            const double value = sample;
            squared += value * value;
            peak = std::max(peak, std::abs(value));
            if (std::abs(value) > 1e-8) ++nonzero;
        }
    }
    const double rms = samples > 0 ? std::sqrt(squared / samples) : 0.0;
    result.insert("samples_checked", static_cast<double>(samples)); result.insert("non_finite_samples", static_cast<double>(nonFinite));
    result.insert("nonzero_samples", static_cast<double>(nonzero)); result.insert("rms", rms); result.insert("peak", peak);
    check(nonFinite == 0 && std::isfinite(rms), "Recording contains NaN or infinite samples");
    check(nonzero > 0 && rms > 1e-7, "Recording contains only silent or effectively zero samples");
    return result;
}

QByteArray recordingFixture(int channels, int frames, float sample = 0.125f) {
    const auto append16 = [](QByteArray& bytes, quint16 value) {
        const auto little = qToLittleEndian(value);
        bytes.append(reinterpret_cast<const char*>(&little), sizeof(little));
    };
    const auto append32 = [](QByteArray& bytes, quint32 value) {
        const auto little = qToLittleEndian(value);
        bytes.append(reinterpret_cast<const char*>(&little), sizeof(little));
    };
    QByteArray body("WAVE", 4);
    const auto chunk = [&](const char* id, const QByteArray& data) {
        body.append(id, 4);
        append32(body, static_cast<quint32>(data.size()));
        body.append(data);
        if (data.size() & 1) body.append('\0');
    };
    chunk("JUNK", QByteArray("x", 1)); // Unknown odd-sized chunk must be skipped with padding.
    QByteArray fmt;
    append16(fmt, 3); append16(fmt, static_cast<quint16>(channels));
    append32(fmt, 48000); append32(fmt, 48000 * channels * sizeof(float));
    append16(fmt, static_cast<quint16>(channels * sizeof(float))); append16(fmt, 32);
    chunk("fmt ", fmt);
    QByteArray fact;
    append32(fact, frames);
    chunk("fact", fact);
    if (channels == 2) {
        const auto frequency = qToLittleEndian(std::bit_cast<quint64>(100000000.0));
        chunk("sdrx", QByteArray(reinterpret_cast<const char*>(&frequency), sizeof(frequency)));
    }
    QByteArray samples;
    samples.reserve(frames * channels * sizeof(float));
    for (int i = 0; i < frames * channels; ++i) append32(samples, std::bit_cast<quint32>(sample));
    chunk("data", samples);
    QByteArray riff("RIFF", 4);
    append32(riff, static_cast<quint32>(body.size()));
    return riff + body;
}

} // namespace

namespace {
bool pumpUntil(const std::function<bool()>& condition, int timeoutMs = 1800) {
    QElapsedTimer timer;
    timer.start();
    do {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (timer.elapsed() < timeoutMs);
    return false;
}
void pumpFor(int ms) { pumpUntil([] { return false; }, ms); }
QByteArray leWords(std::initializer_list<quint32> words) {
    QByteArray bytes;
    for (const auto word : words) {
        char wire[4];
        qToLittleEndian(word, wire);
        bytes.append(wire, sizeof(wire));
    }
    return bytes;
}

QByteArray readLocalWire(QTcpSocket& peer, qsizetype size) {
    require(pumpUntil([&] { return peer.bytesAvailable() >= size; }), "Local fixture did not receive a complete command");
    return peer.read(size);
}

void writeFragmented(QTcpSocket& peer, const QByteArray& frame) {
    for (const auto& part : {frame.left(1), frame.mid(1, 21), frame.mid(22)}) {
        if (part.isEmpty()) continue;
        require(peer.write(part) == part.size(), "Local fixture could not write a fragment");
        peer.flush();
        pumpFor(10);
    }
}

QByteArray spyFrame(quint32 message, const QByteArray& body, quint32 stream = 0,quint32 sequence=0) {
    return leWords({0x020006a4, message, stream, sequence, static_cast<quint32>(body.size())}) + body;
}

QByteArray rfControl(quint16 item, const QByteArray& data) {
    QByteArray header(4, '\0');
    qToLittleEndian(static_cast<quint16>(4 + data.size()), header.data());
    qToLittleEndian(item, header.data() + 2);
    return header + data;
}

QByteArray readRfCommand(QTcpSocket& peer) {
    const auto header = readLocalWire(peer, 2);
    const int size = qFromLittleEndian<quint16>(header.constData()) & 0x1fff;
    require(size >= 4 && size < 32, "RFSPACE control command length is invalid");
    return readLocalWire(peer, size - 2);
}

QByteArray rfDatagram(quint16 sequence, int bits) {
    const auto tone = QByteArray::fromHex(bits == 16 ? "00c00020" : "0000c0000020");
    const auto payload = tone.repeated(bits == 16 ? 256 : 240);
    QByteArray header(4, '\0');
    qToLittleEndian(static_cast<quint16>(0x8000 | (4 + payload.size())), header.data());
    qToLittleEndian(sequence, header.data() + 2);
    return header + payload;
}

QByteArray rtlHeader() { return QByteArray("RTL0\0\0\0\5\0\0\0\2", 12); }
QByteArray rtlCommand(quint8 command, quint32 argument) {
    QByteArray bytes(5, '\0');
    bytes[0] = static_cast<char>(command);
    qToBigEndian(argument, bytes.data() + 1);
    return bytes;
}
// A local, paced fixture only. Its tone data exercises the real transport and the DSP engine.
void streamRtlDemo(QTcpSocket* peer) {
    constexpr std::size_t blockSize = 8192;
    auto* timer = new QTimer(peer);
    timer->setTimerType(Qt::PreciseTimer);
    QObject::connect(peer, &QTcpSocket::disconnected, timer, &QTimer::stop);
    QObject::connect(timer, &QTimer::timeout, peer,
        [peer, demo = std::make_shared<DemoSource>(DemoMode::MultiSignal, 250000.0, false),
         iq = std::vector<cf32>(blockSize), bytes = QByteArray(blockSize * 2, Qt::Uninitialized)]() mutable {
        if (peer->state() != QAbstractSocket::ConnectedState || peer->bytesToWrite() > 65536) return;
        const auto count = demo->read(iq.data(), iq.size());
        for (std::ptrdiff_t i = 0; i < count; ++i) {
            const auto wireByte = [](float part) {
                return static_cast<char>(std::clamp(std::lround(part * 128.0 + 127.5), 0L, 255L));
            };
            bytes[2 * i] = wireByte(iq[static_cast<std::size_t>(i)].real());
            bytes[2 * i + 1] = wireByte(iq[static_cast<std::size_t>(i)].imag());
        }
        if (count > 0) peer->write(bytes.constData(), 2 * count);
    });
    timer->start(33);
}

// Stream a deterministic, receive-only 250 kSa/s fixture over loopback.
// The packet generator writes memory only. No transmitter or antenna opens.
void streamMissionFixture(QTcpSocket* peer,bool image,bool delayed,AppController* oneShot=nullptr) {
    constexpr int fs=250000;
    auto* timer=new QTimer(peer);
    timer->setTimerType(Qt::PreciseTimer);
    QObject::connect(peer,&QTcpSocket::disconnected,timer,&QTimer::stop);
    radio::TxChannel channel;
    channel.mode=radio::TxMode::Packet;channel.source="LAB-7";channel.offset=25000;
    channel.text="!4903.50N/07201.75W-LOCAL";
    auto packet=image ? nullptr : std::make_shared<radio::TxMixer>(std::span(&channel,1),fs);
    peer->write(rtlHeader());
    QObject::connect(timer,&QTimer::timeout,peer,[peer,packet,delayed,oneShot,index=0,phase=.0]() mutable {
        if (peer->state()!=QAbstractSocket::ConnectedState || peer->bytesToWrite()>65536) return;
        std::array<cf32,5000> iq;
        if (oneShot) {
            // Exactly one short packet ends before the live decoder mounts.
            if (oneShot->recordingIq()) ++index;
            if (index>=4 && index<30) packet->read(iq);
            else iq.fill({});
        } else if (delayed && index<2*fs) {
            // Carrier only for the first two seconds. The first observation
            // has no valid protocol. A later snapshot should acquire AX.25.
            for (auto& s:iq) s=cf32(std::polar(.65,kTwoPi*25000*(index++%fs)/fs));
        } else if (packet) packet->read(iq);
        else for (auto& s:iq) {
            const int column=(index*4160LL/fs)%2080;
            const double pattern=column>=4 && column<32 ? (column%4<2 ? 1. : .03) :
                .20+.61*(column%1040)/1040.+.08*std::sin(kTwoPi*column/83);
            const auto audio=pattern*std::sin(kTwoPi*2400*index/fs);
            phase=std::remainder(phase+kTwoPi*(25000+13000*audio)/fs,kTwoPi);
            s=cf32(std::polar(.8,phase));++index;
        }
        QByteArray bytes(2*iq.size(),Qt::Uninitialized);
        for (int i=0;i<int(iq.size());++i) {
            bytes[i*2]=char(std::clamp(std::lround(iq[i].real()*128.+127.5),0L,255L));
            bytes[i*2+1]=char(std::clamp(std::lround(iq[i].imag()*128.+127.5),0L,255L));
        }
        peer->write(bytes);
    });
    timer->start(20);
}

QJsonObject receiveMissionFixture(const QString& directory,bool image,bool delayed) {
    QTcpServer server;
    require(server.listen(QHostAddress::LocalHost),"Cannot open a local receiver fixture");
    QObject::connect(&server,&QTcpServer::newConnection,&server,[&] {
        streamMissionFixture(server.nextPendingConnection(),image,delayed);
    });
    QTemporaryDir dir;
    require(dir.isValid(),"Isolated profile is unavailable");
    AppConfig config;
    config.source.type="rtl_tcp";
    config.source.rtlTcp={"127.0.0.1",server.serverPort(),250000,0,0,true};
    config.source.center_frequency=image ? 137075000 : 144775000;
    config.demod.offset_hz=25000;
    if (delayed) {
        config.recording.segment_mb=1;
        config.recording.sigmf=true;
    }
    config.recording_directory=QDir(directory).absoluteFilePath("observations").toStdString();
    config.audio.muted=true;
    std::string err;
    config.save(std::filesystem::path(dir.filePath("config.toml").toStdWString()),&err);
    const auto hz=config.source.center_frequency+25000;
    if (image) {
        const auto utc=QDateTime::currentDateTimeUtc();
        const auto t=utc.toMSecsSinceEpoch();
        const auto tle=QString("OMM,LAB,2026-001A,%1,15.5,0.0005,51.64,55,100,0,0,U,12346,1,1,0.0001,0,0").arg(utc.toString("yyyy-MM-ddTHH:mm:ss.zzz"));
        const auto p=radio::satellitePosition(tle,0,0,hz,utc,false);
        require(p.contains("lat"),"Generated orbit unavailable");
        QSettings settings(dir.filePath("geo.ini"),QSettings::IniFormat);
        // Include receiver startup, automatic classification and several
        // tracked frequency updates even on a software-rendered CI desktop.
        settings.setValue("jobs",QVariantList{QVariantMap{{"start",t+100},{"end",t+9500},{"mode","NFM"},
            {"source","rtl_tcp"},{"lat",p["lat"]},{"lon",p["lon"]},{"hz",hz},{"kind","sat"},{"decoder","auto"},
            {"tle",tle},{"audio",false},{"name","Synthetic APT"}}});
        settings.sync();
    }
    AppController c(dir.path(),logsFor(dir.path()),nullptr,false);
    auto* g=static_cast<GeoService*>(c.geo());
    bool notified=false;
    QObject::connect(g,&GeoService::aptReady,&c,[&](QUrl path,QString orbit,QString start){
        notified=path.isLocalFile() && !orbit.isEmpty() && start.endsWith("Z");
    });
    if (!image) require(g->plan({{"id",delayed ? "<APRS> & LAB-7" : "APRS"},{"hz",hz}},0,delayed ? 9 : 5,"NFM","auto",false,15000),g->status());
    require(pumpUntil([&]{return !g->reports().isEmpty();},15500),"No mission report: "+g->status());
    const auto job=g->report(g->reports().first().toMap()["id"].toString());
    const auto evidence=job["decode"].toMap();
    const auto detail=" · "+job["result"].toString()+" · "+job["report"].toString();
    require(job["state"]=="completed" && job["mounted"]==(image ? "apt" : "ax25"),"Unexpected auto decision"+detail);
    require(!c.running() && !g->automated() && !c.recordingIq(),"Receiver did not release"+detail);
    if (image) {
        const auto layers=job["registered"].toList();
        const QImage scan(job["image"].toString());
        QVariantMap diagnostics{{"notified",notified},{"width",scan.width()},{"height",scan.height()},
                                {"layers",layers.size()},{"decode",evidence}};
        for (auto key:{"recordedSeconds","startDelayMs","decoderStartedUtc","firstLineUtc","decoderStatus",
                      "minDopplerHz","maxDopplerHz","imageError","registrationError"})
            if (job.contains(key)) diagnostics[key]=job[key];
        require(notified && scan.width()==2080 && scan.height()>=3 && layers.size()==2 &&
                job["minDopplerHz"].toDouble()<job["maxDopplerHz"].toDouble() &&
                !evidence["validated"].toBool() && evidence["state"]=="image-lines",
                "Missing APT image, tracking or registration · "+
                QString::fromUtf8(QJsonDocument::fromVariant(diagnostics).toJson(QJsonDocument::Compact))+detail);
        int channel=0;
        for (const auto& layer:layers) {
            QXmlStreamReader xml(readBytes(layer.toString()));
            int points=0;bool offset=false;
            while (!xml.atEnd()) {
                xml.readNext();
                if (!xml.isStartElement()) continue;
                if (xml.name()==QLatin1String("GCP")) ++points;
                if (xml.name()==QLatin1String("SrcRect"))
                    offset=xml.attributes().value("xOff").toInt()==86+1040*channel && xml.attributes().value("xSize").toInt()==909;
            }
            require(!xml.hasError() && points>=18 && offset,"Invalid georeferenced APT channel"+detail);
            ++channel;
        }
    } else {
        const auto rows=QJsonDocument::fromJson(readBytes(job["telemetry"].toString())).array();
        require(evidence["validated"].toBool() && job["identities"].toStringList().contains("LAB-7") &&
                !rows.isEmpty() && rows.first().toObject()["mission"].toString()==job["id"].toString() &&
                QFileInfo(job["track"].toString()).size()>80,"No validated APRS position"+detail);
        if (delayed) {
            const auto id=job["id"].toString();
            const auto observations=job["observationsLog"].toList();
            require(observations.size()>=2 && observations.front().toMap()["decoder"].toString().isEmpty() &&
                    observations.back().toMap()["decision"]=="validated","No second acquisition after a quiet interval"+detail);
            const auto archived=g->missionEvents(id,200,0);
            const auto saved=QJsonDocument::fromJson(readBytes(job["report"].toString())).object();
            const auto html=readBytes(job["html"].toString());
            const auto features=QJsonDocument::fromJson(readBytes(job["track"].toString())).object()["features"].toArray();
            require(saved["id"].toString()==id && html.contains("&lt;APRS&gt; &amp; LAB-7") && !html.contains("<APRS>") &&
                    archived.size()==rows.size() && rows.size()==saved["archivedEvents"].toInt() &&
                    features.size()==saved["archivedPositions"].toInt() && archived.size()>1 &&
                    g->missionEvents(id,1,1).value(0)==archived.at(1),"Archive, paging, or HTML mismatch"+detail);
            const auto segments=job["segments"].toList();
            int selected=-1;
            for (int i=1;i<segments.size();++i) {
                const auto part=segments[i].toMap();
                if (!part.contains("track")) continue;
                const auto pos=QJsonDocument::fromJson(readBytes(part["track"].toString()).split('\n').first()).object();
                require(pos["mission"].toString()==id && !pos.contains("raw") && !pos.contains("recording") &&
                        pos["id"]=="LAB-7","Invalid per-segment track"+detail);
                selected=i;break;
            }
            require(selected>0 && !g->replay(id,int(segments.size())) && g->replay(id,selected) &&
                    QFileInfo(c.wavPath())==QFileInfo(segments[selected].toMap()["metadata"].toString()),
                    "Could not replay an individual SigMF segment"+detail);
            c.stop();
        }
    }
    return QJsonObject::fromVariantMap(job);
}
} // namespace

int runControllerChecks(const QString& outputDirectory) {
    Report report;
    QTemporaryDir profiles;
    report.run("isolated profiles", [&] {
        require(profiles.isValid(), "Cannot create temporary profiles");
        require(QDir().mkpath(outputDirectory), "Cannot create report directory");
        require(QCoreApplication::instance() != nullptr, "A Qt application is required");
        return QJsonObject{{"audio_started", false}, {"qml_loaded", false}};
    });
    if (report.failed != 0) {
        try {
            writeBytes(QDir(outputDirectory).filePath("report.json"), QJsonDocument(report.json("controller-self-test")).toJson());
        } catch (...) {
        }
        return 2;
    }

    report.run("instant replay saves and reopens a continuous capture with its RF metadata", [&] {
        const QString profile=createProfile(profiles.path(),"replay");
        AppController c(profile,profile,nullptr,false);
        require(c.setRecordingDirectory(QUrl::fromLocalFile(profile)),"Cannot choose replay folder");
        c.start();
        c.enableReplay(true);
        require(pumpUntil([&]{return c.replayState()["seconds"].toDouble()>.25;}),"Replay buffer stayed empty");
        const auto center=c.centerFrequency(), rate=c.sampleRate();
        require(c.saveReplay() && c.replayState()["busy"].toBool(),"Cannot queue IQ replay");
        require(!c.saveReplay(),"Overlapping replay export accepted");
        c.cancelReplayExport();
        require(pumpUntil([&]{return !c.replayState()["busy"].toBool();}) && c.replayState()["file"].toString().isEmpty(),
                "A canceled replay replaced the previous result");
        require(c.saveReplay() && pumpUntil([&]{return !c.replayState()["busy"].toBool();}),"Cannot save IQ replay");
        const QString path=c.replayState()["file"].toString();
        WavIqSource saved(controller_detail::fsPath(path),false,false);
        require(saved.isOpen() && saved.info().sampleRate==rate && saved.info().centerFrequency==center
                && saved.durationSeconds()>=.25 && saved.durationSeconds()<=8,"Invalid replay format or duration");
        std::array<cf32,1024> iq;
        require(saved.read(iq.data(),iq.size())==std::ptrdiff_t(iq.size()) && std::any_of(iq.begin(),iq.end(),[](cf32 v){return std::norm(v)>1e-5;}),"Replay contains no signal");
        const auto recorded=saved.lastRecordedState();
        require(recorded && recorded->sourceIndex && recorded->revision && near(recorded->centerHz,center),
                "Replay lost its first sample or RF configuration");
        c.playReplay(); c.start();
        require(c.sourceId()=="file" && pumpUntil([&]{return c.playbackPosition()>0 && c.playbackDuration()>0;}),"Saved replay did not play");
        c.stop();
        return QJsonObject{{"seconds",saved.durationSeconds()},{"rate",rate},{"center",center}};
    });
    if (!qEnvironmentVariableIsEmpty("SDRX_DAB_CAPTURE")) {
        report.run("DAB+ Mode I recording locks and routes selected programme audio through the VFO", [&] {
            const QString profile=createProfile(profiles.path(),"dab-reception");
            AppController c(profile,profile,nullptr,false);
            require(c.loadRawFile(QUrl::fromLocalFile(qEnvironmentVariable("SDRX_DAB_CAPTURE")),2048000,222064000,"cu8"),"Cannot open DAB capture");
            c.setActiveFrequency(c.centerFrequency());
            require(c.mountReceiver("dab",false,45.45,170,false,{{"service","PULS"}}),"Cannot mount DAB");
            c.start();
            QVariantMap channel;
            require(pumpUntil([&]{const auto rows=c.radioChannels(); if(rows.isEmpty())return false;
                channel=rows.front().toMap(); return channel["frames"].toDouble()>4800 && channel["status"].toString().contains("▶ PULS");},12000),
                "PULS audio not decoded from Bayern I/Q");
            c.unmountReceiver(c.activeVfo()); c.stop();
            require(c.radioChannels().isEmpty(),"DAB remained mounted after stop");
            return QJsonObject{{"service",channel["status"].toString()},{"pcm_frames",channel["frames"].toDouble()}};
        });
    }
    report.run("RTL-TCP protocol preserves fragmented IQ and wire control values", [&] {
        QTcpServer server;
        require(server.listen(QHostAddress::LocalHost, 0), "Cannot listen on localhost for the RTL-TCP test");
        RtlTcpSource source({"127.0.0.1", server.serverPort(), 250000, 197, -12, false}, 100000001.0);
        require(source.start() && !source.ready(), "RTL-TCP transport did not enter its connecting state");
        require(pumpUntil([&] { return server.hasPendingConnections(); }), "RTL-TCP client did not connect");
        auto* peer = server.nextPendingConnection();
        peer->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        const QByteArray header = rtlHeader();
        peer->write(header.left(5));
        pumpFor(30);
        cf32 iq[2]{};
        require(peer->bytesAvailable() == 0 && source.read(iq, 2) == 0 && !source.ready(),
                "A partial RTL0 header enabled decoding or commands");
        peer->write(header.mid(5));
        const auto expected = rtlCommand(2, 250000) + rtlCommand(3, 1) + rtlCommand(4, 197)
                            + rtlCommand(5, static_cast<quint32>(-12)) + rtlCommand(1, 100000001);
        require(pumpUntil([&] { return peer->bytesAvailable() >= expected.size(); }) && peer->readAll() == expected,
                "RTL-TCP initial commands had wrong order, byte order, gain units, or frequency");
        pumpFor(100);
        peer->write(QByteArray(1, '\0'));
        pumpFor(35);
        require(source.read(iq, 2) == 0, "An unmatched I byte produced a complete sample");
        peer->write(QByteArray::fromHex("ff807f"));
        require(pumpUntil([&] { return source.ready(); }), "Complete IQ did not mark the source ready");
        require(source.read(iq, 2) == 2 && near(iq[0].real(), -127.5 / 128.0, 1e-7)
                    && near(iq[0].imag(), 127.5 / 128.0, 1e-7) && near(iq[1].real(), 0.5 / 128.0, 1e-7)
                    && near(iq[1].imag(), -0.5 / 128.0, 1e-7), "Fragmented unsigned IQ decoded incorrectly");

        // Overflow is bounded and counted. A subsequent LO change drops old queued IQ.
        peer->write(QByteArray(400000, '\0'));
        require(pumpUntil([&] { return source.droppedSamples() > 0; }), "RTL-TCP queue overflow was not counted");
        require(source.setCenterFrequency(101000000.0) && !source.ready() && source.read(iq, 2) == 0,
                "Retune left stale IQ in the source queue");
        require(pumpUntil([&] { return peer->bytesAvailable() >= 5; }) && peer->readAll() == rtlCommand(1, 101000000),
                "The live center frequency did not reach rtl_tcp");
        require(!source.setCenterFrequency(4294967296.0), "RTL-TCP allowed an overflowing center frequency");
        require(source.tuneStatus().pending,"RTL-TCP settling was not indicated");
        peer->write(QByteArray::fromHex("7f"));peer->flush();
        pumpFor(100);
        peer->write(QByteArray::fromHex("ab2080"));
        require(pumpUntil([&] { return source.ready(); }) && source.read(iq, 2) == 1
                    && near(iq[0].real(), (32.0 - 127.5) / 128, 1e-7), "RTL-TCP did not recover data after a retune");
        require(source.tuneStatus().estimated && !source.tuneStatus().pending && source.tuneStatus().roundTripMs<0
             && source.tuneStatus().settleMs>=75,"Unacknowledged RTL tuning presented as measured");
        peer->disconnectFromHost();
        require(pumpUntil([&] { return source.read(iq, 2) < 0; }) && !source.ready() && !source.lastError().empty(),
                "Server disconnect was not propagated to the reader");
        return QJsonObject{{"fragmented_header", true}, {"fragmented_iq", true}, {"overflow_counted", true},
                           {"retune_hz", 101000000}, {"disconnect_reported", true}};
    });
    report.run("RTL-TCP handshake failure, timeout and pending connection cancellation", [&] {
        QTcpServer server;
        require(server.listen(QHostAddress::LocalHost, 0), "Cannot listen for the bad handshake test");
        RtlTcpSource source({"127.0.0.1", server.serverPort()}, 100000000.0);
        const auto accept = [&] {
            require(source.start() && pumpUntil([&] { return server.hasPendingConnections(); }), "Cannot connect to the test receiver");
            return server.nextPendingConnection();
        };
        auto* wrong = accept();
        wrong->write(QByteArray(12, 'x'));
        cf32 iq{};
        require(pumpUntil([&] { return source.read(&iq, 1) < 0; }) && source.lastError().find("RTL0") != std::string::npos,
                "Unexpected server signature was accepted as IQ");
        accept(); // Neither a header nor samples arrive.
        require(pumpUntil([&] { return source.read(&iq, 1) < 0; }, 5500) && source.lastError().find("超时") != std::string::npos,
                "Silent server did not time out");
        accept();
        QElapsedTimer stopping;
        stopping.start();
        source.stop();
        require(stopping.elapsed() < 500 && !source.ready() && source.read(&iq, 1) == 0,
                "Cancelling a pending RTL-TCP connection blocked the receiver");
        return QJsonObject{{"wrong_protocol_rejected", true}, {"silent_server_timed_out", true},
                           {"cancel_ms", static_cast<double>(stopping.elapsed())}};
    });
    report.run("RTL-TCP source selection, persisted settings and receiver lifecycle", [&] {
        const QString profile = createProfile(profiles.path(), "rtl-tcp");
        QTcpServer server;
        require(server.listen(QHostAddress::LocalHost, 0), "Cannot listen for the controller RTL-TCP test");
        AppController c(profile, profile, nullptr, false);
        c.start();
        require(c.running(), "Could not start the original demonstration");
        const double localRate = c.requestedSampleRate();
        c.setSourceIndex(3);
        require(c.sourceIndex() == 3 && !c.running() && !server.hasPendingConnections(), "Source selection auto-dialled RTL-TCP");
        require(!c.configureRtlTcp("tcp://127.0.0.1", server.serverPort(), "250 kSa/s", 18.5, -3, true)
                    && !c.configureRtlTcp("127.0.0.1", server.serverPort(), "500 kSa/s", 18.5, -3, true),
                "Invalid host notation or unsupported sample rate was accepted");
        require(c.configureRtlTcp("127.0.0.1", server.serverPort(), "250 kSa/s", 18.5, -3, true)
                    && near(c.sampleRate(), 250000.0), "Controller did not build the configured RTL-TCP source");
        c.saveNow();
        c.start();
        require(c.running() && !c.receiveReady() && pumpUntil([&] { return server.hasPendingConnections(); }),
                "Controller did not expose pending connection state");
        c.toggleIqRecording();
        require(!c.recordingIq(), "IQ recording started before the remote source was ready");
        auto* peer = server.nextPendingConnection();
        peer->write(rtlHeader());
        const auto expected = rtlCommand(2, 250000) + rtlCommand(3, 0) + rtlCommand(5, static_cast<quint32>(-3)) + rtlCommand(1, 100000000);
        require(pumpUntil([&] { return peer->bytesAvailable() >= expected.size(); }) && peer->readAll() == expected,
                "Connection settings did not reach rtl_tcp");
        streamRtlDemo(peer);
        require(pumpUntil([&] { return c.receiveReady() && c.fftFps() > 0.0; }, 2400),
                "Remote IQ did not reach the receiver and FFT");
        peer->disconnectFromHost();
        require(pumpUntil([&] { return !c.running(); }) && !c.receiveReady(), "The controller did not stop after a network disconnect");
        AppController restored(profile, profile, nullptr, false);
        require(restored.sourceIndex() == 3 && restored.rtlTcpSettings().value("host").toString() == "127.0.0.1"
                    && restored.rtlTcpSettings().value("port").toInt() == server.serverPort()
                    && near(restored.sampleRate(), 250000.0), "RTL-TCP profile did not restore");
        restored.setSourceIndex(0);
        require(near(restored.requestedSampleRate(), localRate), "RTL-TCP rate replaced the other source's requested rate");
        return QJsonObject{{"source_ready", true}, {"fft_received_remote_iq", true}, {"settings_round_trip", true},
                           {"blocked_iq_recording_while_pending", true}};
    });

    report.run("SpyServer fragmented negotiation, signed IQ, retune and shared center", [&] {
        QTcpServer server;
        require(server.listen(QHostAddress::LocalHost), "Cannot start local SpyServer fixture");
        SpyServerSettings settings;
        settings.port = server.serverPort();
        settings.format = 3;
        settings.gainIndex = 17;
        NetworkIqSource source(settings, 100e6);
        require(source.start(nullptr) && pumpUntil([&] { return server.hasPendingConnections(); }), "SpyServer did not connect");
        auto* peer = server.nextPendingConnection();
        require(readLocalWire(*peer, 16) == leWords({0, 8, 0x020006a4}) + "SDRX", "SpyServer HELLO differs from protocol");
        const auto deviceInfo = spyFrame(0, leWords({1, 1234, 4800000, 4200000, 5, 22, 21, 24000000, 1800000000, 12, 3, 2}));
        const auto sync = [](bool canControl, quint32 center) {
            return spyFrame(1, leWords({canControl ? 1u : 0u, 17, center, center, center, 24000000, 1800000000, 24000000, 1800000000}));
        };
        writeFragmented(*peer, deviceInfo);
        writeFragmented(*peer, sync(true, 102000000));
        const QByteArray expected = leWords({2, 8, 0, 1, 2, 8, 100, 2, 2, 8, 102, 3, 2, 8, 101, 100000000,
                                             2, 8, 2, 17, 2, 8, 103, 0, 2, 8, 1, 1});
        require(readLocalWire(*peer, expected.size()) == expected, "SpyServer ignored requested gain, format or decimation");
        const auto samples = spyFrame(101 | (6u << 16), QByteArray::fromHex("00c00020"), 1);
        writeFragmented(*peer,samples);
        require(!source.ready() && source.tuneStatus().pending,"IQ published before initial SpyServer confirmation");
        writeFragmented(*peer,sync(true,100000000));
        writeFragmented(*peer, samples);
        cf32 sample;
        require(pumpUntil([&] { return source.ready(); }) && source.read(&sample, 1) == 1
                    && near(sample.real(), -0.5 * std::pow(10.0, -0.3), 1e-6)
                    && near(sample.imag(), 0.25 * std::pow(10.0, -0.3), 1e-6)
                    && near(source.streamSampleRate(), 600000) && source.lastReadCenterFrequency() == 100e6,
                "Negotiated format or signed, gain-corrected SpyServer IQ was wrong");
        require(source.setCenterFrequency(101e6) && !source.ready()
                    && readLocalWire(*peer, 16) == leWords({2, 8, 101, 101000000}), "SpyServer retune was not sent");
        pumpFor(125);
        writeFragmented(*peer,samples);
        writeFragmented(*peer,sync(true,100000000));
        require(!source.ready() && source.read(&sample,1)==0,"Delayed IQ was labelled with the new SpyServer center");
        writeFragmented(*peer,sync(true,101000000));
        peer->write(samples);
        require(pumpUntil([&] { return source.ready() && source.streamInfo().centerFrequency == 101e6; }),
                "No IQ at the new SpyServer center");
        require(source.tuneStatus().roundTripMs>=125 && !source.tuneStatus().pending && source.tuneStatus().discarded>=2,
                "SpyServer readback timing missing");
        peer->write(spyFrame(101,QByteArray::fromHex("00c00020"),1,1)+spyFrame(101,QByteArray::fromHex("00c00020"),1,4));
        require(pumpUntil([&]{return source.status().lostPackets==2;}) && source.tuneStatus().unknownPackets==2,
                "SpyServer IQ counter loss was not marked unknown");
        peer->write(spyFrame(101,QByteArray::fromHex("00c00020"),1,0));
        require(pumpUntil([&]{return source.tuneStatus().restarts==1;}),"SpyServer IQ sequence restart not recognized");
        writeFragmented(*peer, sync(false, 102000000));
        require(pumpUntil([&] { return !source.ready() && !source.status().canTune; }) && !source.setCenterFrequency(103e6),
                "Shared SpyServer tuning permissions or stale IQ were not refreshed");
        peer->write(samples);
        require(pumpUntil([&] { return source.ready(); }) && source.read(&sample, 1) == 1
                    && source.lastReadCenterFrequency() == 102e6, "Shared-server IQ did not follow its new center");
        peer->disconnectFromHost();
        require(pumpUntil([&] { return source.read(&sample, 1) < 0; }) && !source.lastError().empty(),
                "SpyServer disconnect did not reach the receiver");
        source.stop();
        require(source.start(nullptr) && pumpUntil([&] { return server.hasPendingConnections(); }), "SpyServer did not reconnect");
        QElapsedTimer timer;
        timer.start();
        source.stop();
        require(!source.ready() && timer.elapsed() < 500, "Cancelling a SpyServer handshake blocked the receiver");
        return QJsonObject{{"sample_rate", 600000}, {"shared_center", 102000000}, {"cancel_ms", timer.elapsed()}};
    });
    report.run("SpyServer retains saved tuning offline and applies the negotiated IQ window", [&] {
        QTcpServer server;
        require(server.listen(QHostAddress::LocalHost), "Cannot start local SpyServer fixture");
        const QString profile = createProfile(profiles.path(), "spyserver-saved-window");
        writeBytes(QDir(profile).filePath("config.toml"), QByteArray(R"([source]
type = "spyserver"
center_frequency = 100000000
[source.spyserver]
port = )") + QByteArray::number(server.serverPort()) + R"(
[demod]
mode = "WFM"
offset_hz = 500000
bandwidth_hz = 1500000
[display]
zoom = 4
view_offset_hz = 500000
)");
        const auto checkOffline = [](const AppController& c) {
            require(c.sourceId() == "spyserver" && !c.receiveReady()
                        && near(c.tunedOffset(), 500000.0) && near(c.bandwidthHz(), 1500000.0)
                        && near(c.viewOffset(), 500000.0),
                    "Offline SpyServer was clamped to the placeholder rate");
        };
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            pumpFor(250); // Allow an offline stats update before the profile is saved.
            checkOffline(c);
            c.saveNow();
        }
        AppController c(profile, logsFor(profile), nullptr, false);
        checkOffline(c);
        c.start();
        require(pumpUntil([&] { return server.hasPendingConnections(); }), "Saved SpyServer did not connect");
        auto* peer = server.nextPendingConnection();
        require(readLocalWire(*peer, 16) == leWords({0, 8, 0x020006a4}) + "SDRX", "SpyServer HELLO did not arrive");
        const auto deviceInfo = spyFrame(0, leWords({4, 1234, 4800000, 4200000, 4, 0, 0, 100000, 1800000000, 16, 1, 2}));
        const auto sync = spyFrame(1, leWords({0, 0, 100000000, 100000000, 100000000, 100000, 1800000000, 100000, 1800000000}));
        writeFragmented(*peer, deviceInfo);
        writeFragmented(*peer, sync);
        readLocalWire(*peer, 4 * 16); // Stream mode, format, decimation and start.
        require(!c.receiveReady() && near(c.tunedOffset(), 500000.0), "Handshake clamped tuning before IQ arrived");
        writeFragmented(*peer, spyFrame(101, QByteArray::fromHex("00c00020").repeated(8192), 1));
        require(pumpUntil([&] { return c.receiveReady(); }) && near(c.sampleRate(), 2400000.0)
                    && near(c.bandwidthHz(), 1500000.0) && near(c.viewOffset(), 500000.0)
                    && near(c.tunedOffset(), 449999.0) && c.frontendStatus().value("model").toString() == "AOR IQ",
                "SpyServer did not preserve the valid settings and fit the passband to negotiated IQ");
        return QJsonObject{{"negotiated_rate", c.sampleRate()}, {"tune_offset", c.tunedOffset()}, {"view_offset", c.viewOffset()}};
    });
    report.run("AOR device-default rate preserves both VFOs and the viewport while offline", [&] {
        const QString profile = createProfile(profiles.path(), "aor-default-rate");
        const auto path = QDir(profile).filePath("config.toml");
        writeBytes(path, R"(schema_version = 3
[source]
type = "aor_iq"
center_frequency = 100000000
[source.aor_iq]
sample_rate = 0
[demod]
offset_hz = 500000
bandwidth_hz = 1500000
[display]
zoom = 8
view_offset_hz = 500000
[secondary]
enabled = true
frequency = 100400000
bandwidth_hz = 1400000
)");
        const auto check = [](const AppController& c) {
            require(c.sampleRatePending() && near(c.tunedOffset(), 500000) && near(c.bandwidthHz(), 1500000)
                        && near(c.viewOffset(), 500000) && c.settings().value("secondary.enabled").toBool()
                        && near(c.settings().value("secondary.bandwidth_hz").toDouble(), 1400000),
                    "AOR device-default profile was clipped before IQ arrived");
        };
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            pumpFor(300);
            c.setTunedFrequency(100600000);
            require(near(c.centerFrequency(), 100000000) && near(c.tunedOffset(), 600000),
                    "Offline tuning retuned the center using the AOR placeholder");
            c.setTunedFrequency(100500000);
            c.setAgcEnabled(true); // Reapplies both demodulators while the input rate is unknown.
            require(c.setSetting("secondary.volume", 0.4), "Cannot edit offline VFO B");
            check(c);
        }
        {
            AppController restored(profile, logsFor(profile), nullptr, false);
            check(restored);
        }
        auto config = AppConfig::load(controller_detail::fsPath(path), nullptr);
        config.source.aorIq.sampleRate = 1125000;
        require(config.save(controller_detail::fsPath(path), nullptr), "Cannot set an explicit AOR rate");
        AppController fixed(profile, logsFor(profile), nullptr, false);
        require(!fixed.sampleRatePending() && near(fixed.tunedOffset(), 112499) && near(fixed.bandwidthHz(), 900000)
                    && near(fixed.viewOffset(), 492187.5) && !fixed.settings().value("secondary.enabled").toBool(),
                "Explicit AOR rate did not enforce the physical window");
        return controllerState(fixed);
    });
    report.run("RFSPACE negotiated format, converter offsets, 40-bit retune and UDP sequence wrap", [&] {
        for (int bits : {16, 24}) {
            QTcpServer server;
            QUdpSocket udp;
            require(server.listen(QHostAddress::LocalHost), "Cannot start local RFSPACE fixture");
            RfspaceSettings settings;
            settings.port = server.serverPort();
            settings.bits = bits;
            settings.attenuationDb = -20;
            const int shift = bits == 16 ? 125000000 : -10000000;
            settings.frequencyShiftHz = shift;
            NetworkIqSource source(settings, 25e6 + shift);
            require(!source.setCenterFrequency(bits == 16 ? 1.0 : kMaxReceiveFrequencyHz),
                    "RFSPACE accepted a display center outside the offset radio range");
            require(source.start(nullptr) && pumpUntil([&] { return server.hasPendingConnections(); }), "RFSPACE did not connect");
            auto* peer = server.nextPendingConnection();
            require(readRfCommand(*peer) == QByteArray::fromHex("0100")
                        && readRfCommand(*peer) == QByteArray::fromHex("180000010000")
                        && readRfCommand(*peer) == QByteArray::fromHex("b80000") + leWords({245760}), "RFSPACE startup wire settings were wrong");
            peer->write(rfControl(1, QByteArray("NetSDR Fixture\0", 15)));
            writeFragmented(*peer, rfControl(0xb8, QByteArray(1, '\0') + leWords({250000})));
            const auto tune = readRfCommand(*peer);
            require(tune == QByteArray::fromHex("200000") + leWords({25000000}) + QByteArray(1, '\0')
                        && readRfCommand(*peer) == QByteArray::fromHex("380000ec")
                        && readRfCommand(*peer) == QByteArray::fromHex(bits == 16 ? "180080020000" : "180080028000"),
                    "RFSPACE tune, signed attenuation or stream mode did not reach the server");
            const auto push = [&](quint16 seq) {
                const auto bytes = rfDatagram(seq, bits);
                require(udp.writeDatagram(bytes, QHostAddress::LocalHost, server.serverPort()) == bytes.size(), "RFSPACE fixture could not send IQ");
            };
            push(65534);
            pumpFor(30);
            require(!source.ready(), "RFSPACE published IQ before RF frequency was acknowledged");
            writeFragmented(*peer, rfControl(0x20, tune.mid(2)));
            pumpFor(125);
            push(65535);
            push(1);
            push(1);
            push(3);
            cf32 sample;
            require(pumpUntil([&] { return source.ready() && source.status().lostPackets == 1; })
                        && source.read(&sample, 1) == 1 && near(sample.real(), -0.5, 1e-6) && near(sample.imag(), 0.25, 1e-6)
                        && source.streamSampleRate() == 250000.0 && source.streamInfo().centerFrequency == 25e6 + shift
                        && source.lastReadCenterFrequency() == 25e6 + shift
                        && source.droppedSamples() == (bits == 16 ? 256 : 240),
                    "RFSPACE IQ, rate readback or sequence loss at wrap was wrong");
            auto shorter=rfDatagram(5,bits).left(bits==16?516:388);
            qToLittleEndian(quint16(0x8000|shorter.size()),shorter.data());
            udp.writeDatagram(shorter,QHostAddress::LocalHost,server.serverPort());
            require(pumpUntil([&]{return source.status().lostPackets==2;}) &&
                source.tuneStatus().unknownPackets==1 && source.droppedSamples()==(bits==16?256:240),
                "Variable RFSPACE packet size fabricated a sample count");
            require(source.setCenterFrequency(5e9 + shift) && !source.ready(), "RFSPACE retune was rejected");
            const auto retune = readRfCommand(*peer);
            require(retune == QByteArray::fromHex("200000") + leWords({705032704}) + QByteArray(1, '\1'), "RFSPACE 40-bit tune is incorrect");
            writeFragmented(*peer, rfControl(0x20, QByteArray(1, '\0') + leWords({705032704 - 25}) + QByteArray(1, '\1')));
            pumpFor(125);
            push(6);
            require(pumpUntil([&] { return source.ready() && source.streamInfo().centerFrequency == 4999999975.0 + shift; })
                        && source.read(&sample, 1) == 1 && source.lastReadCenterFrequency() == 4999999975.0 + shift,
                    "RFSPACE failed to apply the offset to its acknowledged center and IQ sample metadata");
            peer->disconnectFromHost();
            require(pumpUntil([&] { return source.read(&sample, 1) < 0; }), "RFSPACE did not notice the TCP disconnect");
        }
        return QJsonObject{{"bit_depths", QJsonArray{16, 24}}, {"sample_rate", 250000}, {"lost_packets", 1}};
    });
    report.run("RFSPACE switches to 16-bit at high rates and rejects invalid 24-bit readback", [&] {
        const QString profile = createProfile(profiles.path(), "rfspace-bit-depth");
        AppController c(profile, logsFor(profile), nullptr, false);
        c.setSourceIndex(5);
        require(c.sourceId() == "rfspace" && c.frontendOptions().value("bits").toInt() == 24,
                "RFSPACE 24-bit default was unavailable");
        require(c.setFrontendOption("rate", kRfspaceMaxRate24)
                    && c.frontendOptions().value("bits").toInt() == 24
                    && c.setFrontendOption("rate", kRfspaceMaxRate24 + 1)
                    && c.frontendOptions().value("bits").toInt() == 16,
                "RFSPACE did not switch to 16-bit just above the 24-bit boundary");
        require(!c.setFrontendOption("bits", 24) && !c.setFrontendOption("rate", 31000)
                    && !c.setFrontendOption("rate", kRfspaceMaxRate16 + 1), "Invalid RFSPACE settings were accepted");

        QTcpServer server;
        require(server.listen(QHostAddress::LocalHost), "Cannot start RFSPACE invalid-rate fixture");
        RfspaceSettings settings;
        settings.port = server.serverPort();
        NetworkIqSource source(settings, 25e6);
        require(source.start(nullptr) && pumpUntil([&] { return server.hasPendingConnections(); }), "RFSPACE did not connect");
        auto* peer = server.nextPendingConnection();
        readRfCommand(*peer);
        readRfCommand(*peer);
        readRfCommand(*peer);
        writeFragmented(*peer, rfControl(0xb8, QByteArray(1, '\0') + leWords({kRfspaceMaxRate24 + 1})));
        cf32 sample;
        require(pumpUntil([&] { return source.read(&sample, 1) < 0; }) && !source.ready()
                    && source.streamSampleRate() == settings.sampleRate
                    && QString::fromStdString(source.lastError()).contains(QStringLiteral("超出所选位深")),
                "Invalid RFSPACE readback replaced the rate or failed to report a protocol error");
        return QJsonObject{{"max_24_bit_rate", kRfspaceMaxRate24}, {"automatic_bits", c.frontendOptions().value("bits").toInt()}};
    });
    report.run("paused trace, peak and bin measurements select the same sample window", [&] {
        SpectrumItem plot;
        auto push=[&](int i,int bin,float power,int revision=1) {
            auto frame=std::make_shared<SpectrumFrame>();
            frame->db.assign(1024,-120.f); frame->db[bin]=power;
            frame->sampleRate=1024000.; frame->centerFrequency=100e6;
            frame->fftSize=1024; frame->peakDb=power; frame->peakBin=bin;
            frame->sampleStart=1024*i; frame->sampleEnd=1024*(i+1);
            frame->sequence=i+1; frame->rfRevision=revision; frame->timeEpoch=revision;
            plot.pushFrame(frame);
        };
        push(0,510,-20); push(250,513,-30);
        plot.setWaterfallPaused(true);
        push(500,518,-45);
        require(near(plot.peakOffset(),6000) && near(plot.peakPower(),-45),"Paused waterfall must retain live spectrum");
        plot.stepReview(1);
        push(750,527,-60);
        require(near(plot.reviewAge(),.25,1.e-9) && near(plot.peakOffset(),-2000) && near(plot.peakPower(),-20) &&
                near(plot.binPower(100e6-2000),plot.peakPower()),"Historical peak changed under the cursor");
        plot.stepReview(-1);
        require(near(plot.peakPower(),-60) && near(plot.peakOffset(),15000),"Returning to live peak did not work");
        plot.setWaterfallPaused(false);
        push(1000,517,-34,2);
        plot.setWaterfallPaused(true); plot.stepReview(1);
        require(!std::isfinite(plot.reviewAge()),"Unknown gap was given a synthetic time");
        plot.clearHistory();
        require(!plot.hasPeak() && !plot.reviewDepth() && !std::isfinite(plot.rowDelta(0.,.1)),"Stale history after reset");
        return QJsonObject{{"pulse_interval_ms",250},{"historical_peak_hz",-2000},{"live_peak_hz",15000}};
    });
    report.run("50 ms AM capture completes before the first 4M display window", [&] {
        const auto profile=createProfile(profiles.path(),"burst-4m");
        const auto path=QDir(profile).filePath("pulse.cf32");
        constexpr int rate=1024000;
        std::mt19937 random(425);
        std::uniform_real_distribution<float> noise(-.0003f,.0003f);
        auto block=[&](bool carrier) {
            std::vector<cf32> iq(rate/100);
            for (std::size_t i=0;i<iq.size();++i) {
                iq[i]={noise(random),noise(random)};
                if (carrier) iq[i]+=std::polar(.45f+.25f*float(std::cos(kTwoPi*i/1024)),float(kTwoPi*(i%8)/8));
            }
            return QByteArray(reinterpret_cast<const char*>(iq.data()),qsizetype(iq.size()*sizeof(cf32)));
        };
        const auto quiet=block(false);
        writeBytes(path,quiet.repeated(95)+block(true).repeated(5)+quiet.repeated(200));
        AppController c(profile,logsFor(profile),nullptr,false);
        require(c.loadRawFile(QUrl::fromLocalFile(path),rate,100e6,"cf32_le") &&
                c.setRecordingDirectory(QUrl::fromLocalFile(profile)),"Cannot set up AM burst capture");
        c.setFftSize(kMaxFftSize);
        c.start();
        require(pumpUntil([&]{return c.receiveReady();}) && c.armBursts(true,"AM",18,1),"Cannot arm AM capture");
        require(pumpUntil([&]{auto s=c.burstCapture();return s["count"].toInt()>0 && s["active"].toStringList().isEmpty();},3500),
                "Burst detector waited for the main display or missed a 50 ms pulse");
        const auto s=c.burstCapture();
        const auto first=s["firstSample"].toLongLong(),trigger=s["triggerSample"].toLongLong();
        const auto file=s["file"].toString();
        require(c.fftSize()==kMaxFftSize && s["count"].toInt()==1 && !s["dropped"].toLongLong() &&
                first<rate*95/100 && trigger<rate && trigger>first && QFileInfo(file).size()>130000 &&
                readBytes(file+".json").contains("burst.first_source_sample"),"AM pre-trigger samples or capture metadata missing");
        c.armBursts(false,"AM",18,1);
        c.stop();
        return QJsonObject{{"first_sample",first},{"trigger_window",trigger},{"onset",rate*95/100},
                           {"sample_rate",rate},{"display_fft",kMaxFftSize},{"wav_bytes",QFileInfo(file).size()}};
    });
    report.run("scheduled IQ records real data and stops automatically", [&] {
        const QString profile = createProfile(profiles.path(), "scheduled-iq");
        AppController c(profile, logsFor(profile), nullptr, false);
        const auto folder = QDir(profile).filePath("recordings");
        require(c.setRecordingDirectory(QUrl::fromLocalFile(folder)) && c.setSetting("recording.iq_duration_seconds", 1),
                "Cannot configure a one-second IQ recording");
        c.start();
        require(pumpUntil([&] { return c.receiveReady(); }), "Demo receiver did not start");
        require(c.scheduleIqRecording(1) && c.recordingProgress().value("startIn").toInt() > 0 && !c.recordingIq(),
                "Scheduled recording did not wait for its start time");
        require(pumpUntil([&] { return c.recordingIq(); }, 3000), "Scheduled recording did not start");
        const QString path = c.recordingStatus();
        require(QFileInfo(path).absolutePath() == folder && c.recordingProgress().value("limit").toInt() == 1,
                "Scheduled IQ output or duration is wrong");
        require(pumpUntil([&] { return !c.recordingIq(); }, 3000) && c.running(), "Timed IQ did not stop independently of reception");
        return inspectRecording(path, 2);
    });
    report.run("calendar IQ owns its temporary tuning only and preserves the operator profile", [&] {
        auto due=[](AppController& c,int seconds) {const auto t=QTime::currentTime();return c.configureDaily(t.hour()*60+t.minute(),seconds,"100.525 MHz",127);};
        for (const QString end : {"timeout","cancel","source","quit","busy"}) {
            const auto profile=createProfile(profiles.path(),"daily-"+end); const auto cfg=QDir(profile).filePath("config.toml");
            double center=0,offset=0;
            {
                AppController c(profile,logsFor(profile),nullptr,false); center=c.centerFrequency(); offset=c.tunedOffset();
                require(c.setSetting("source.demo_free_tuning",true) && c.setRecordingDirectory(QUrl::fromLocalFile(profile)),"Cannot configure calendar fixture");
                if (end=="busy") {
                    c.toggleAudioRecording(); require(c.recordingAudio() && due(c,5),"Could not arrange conflict");
                    require(!c.recordingProgress()["dailyActive"].toBool() && c.tunedOffset()==offset && c.recordingAudio(),"Calendar interrupted manual recording");
                    c.toggleAudioRecording(); continue;
                }
                if (end=="cancel") c.start();
                require(due(c,end=="timeout" ? 1:15) && pumpUntil([&]{return c.recordingIq();},5500),"Calendar did not start IQ");
                require(c.tunedFrequency()==100525000. && c.centerFrequency()!=center,"Calendar did not retune");
                const auto path=c.recordingStatus(); c.saveNow();
                const auto saved=AppConfig::load(controller_detail::fsPath(cfg),nullptr);
                require(saved.source.center_frequency==center && saved.demod.offset_hz==offset && !saved.recording.daily_last_date.empty(),"Temporary tune leaked to config");
                if (end!="quit") {
                    if (end!="timeout") pumpFor(750);
                    if (end=="cancel") c.toggleIqRecording();
                    if (end=="source") { c.setSourceIndex(1); c.setSourceIndex(0); }
                    require(pumpUntil([&]{return !c.recordingIq() && !c.recordingProgress()["dailyActive"].toBool();},3000),"Calendar did not finish");
                    require(c.running()==(end=="cancel") && c.centerFrequency()==center && c.tunedOffset()==offset,"Calendar did not restore original tuning or operating state");
                    require(inspectRecording(path,2).value("sample_frames").toDouble()>0,"Calendar wrote no IQ");
                }
            }
            const auto saved=AppConfig::load(controller_detail::fsPath(cfg),nullptr);
            require(saved.source.center_frequency==center && saved.demod.offset_hz==offset,"Temporary tuning survived teardown");
        }
        return QJsonObject{{"endings",5}};
    });
    report.run("Independent daily and UTC jobs retry overlaps, respect manual capture and expire across sleep", [&] {
        const auto profile=createProfile(profiles.path(),"calendar-overlap");
        const auto stamp=[](int seconds){return QDateTime::currentDateTimeUtc().addSecs(seconds).toString(Qt::ISODateWithMs);};
        auto job=[](AppController& c,bool once) {
            for (const auto& row:c.settings()["recording.jobs"].toList())
                if (row.toMap()["once"].toBool()==once) return row.toMap();
            return QVariantMap{};
        };
        QString onceId;
        {
            AppController c(profile,logsFor(profile),nullptr,false);
            require(c.setRecordingDirectory(QUrl::fromLocalFile(profile)),"Calendar directory");
            const auto t=QTime::currentTime();
            require(c.configureDaily(t.hour()*60+t.minute(),60,"100.525 MHz",127)
                && pumpUntil([&]{return c.recordingIq();},2800),"Daily did not start");
            const auto dailyFile=c.recordingStatus();
            require(c.scheduleUtcWindow(stamp(-1),stamp(30),"100.025 MHz"),"Failed to queue UTC over daily");
            const auto pending=job(c,true);
            onceId=pending["id"].toString();
            require(!onceId.isEmpty() && job(c,false)["id"]!=onceId && pending["state"]=="conflict"
                    && pending["hz"].toDouble()==100025000 && c.recordingStatus()==dailyFile && c.tunedFrequency()==100525000,
                    "Overlapping UTC interrupted or replaced the daily run");
            require(c.setDailyIqSchedule(-1,60) && pumpUntil([&]{return c.recordingIq();},2800)
                    && c.recordingProgress()["onceActive"].toBool() && c.tunedFrequency()==100025000,
                    "UTC did not retry after release");
            c.cancelUtcWindow();
            require(!c.running() && !c.recordingIq() && job(c,true)["conflict"].toBool(),"Standby not restored");
            c.toggleIqRecording(); const auto manual=c.recordingStatus();
            require(c.recordingIq() && c.scheduleUtcWindow(stamp(-1),stamp(15),"101 MHz"),"Manual fixture");
            ControllerTestAccess::tick(c,QDateTime::currentMSecsSinceEpoch()+90000000);
            require(c.recordingIq() && c.recordingStatus()==manual && job(c,true)["state"]=="expired"
                    && job(c,true)["conflict"].toBool(),"Sleep expiration interrupted manual IQ");
            c.toggleIqRecording(); c.stop();
        }
        AppController c(profile,logsFor(profile),nullptr,false);
        require(job(c,true)["state"]=="expired" && c.settings()["recording.jobs"].toList().size()>=3,
                "Calendar ledger lost on restart");
        const auto t=QTime::currentTime().addSecs(120);
        require(c.configureDaily(t.hour()*60+t.minute(),120,"101 MHz",127)
                && c.scheduleUtcWindow(stamp(100),stamp(200),"100 MHz"),"Concurrent fixture");
        const auto first=ControllerTestAccess::coincide(c);
        ControllerTestAccess::tick(c,first);
        require(c.recordingProgress()["onceActive"].toBool() && job(c,false)["state"]=="conflict","UTC lost a simultaneous start");
        ControllerTestAccess::tick(c,first+250000);
        require(!c.running() && job(c,true)["state"]=="expired" && !c.recordingIq(),"Missing first sample passed the deadline");
        return QJsonObject{{"overlap_id",onceId},{"rows",c.settings()["recording.jobs"].toList().size()}};
    });
    report.run("Calendar recovers the remaining overnight window and yields pending tuning to manual audio", [&] {
        const auto profile=createProfile(profiles.path(),"calendar-midnight");
        AppController c(profile,logsFor(profile),nullptr,false);
        const auto day=QDate::currentDate().addDays(3);
        const auto midnight=QDateTime(day,QTime(0,0));
        const auto iso=[&](int seconds){return midnight.addSecs(seconds).toUTC().toString(Qt::ISODate);};
        require(!c.previewScheduleOverlap(iso(0),iso(100),1439,180,127).isEmpty()
             && c.previewScheduleOverlap(iso(120),iso(180),1439,180,127).isEmpty(),"Overlap preview missed midnight or included an adjacent interval");
        const auto later=QTime::currentTime().addSecs(300);
        require(c.setRecordingDirectory(QUrl::fromLocalFile(profile)) &&
                c.configureDaily(later.hour()*60+later.minute(),180,"100.525 MHz",127),"Daily setup failed");
        const auto original=c.tunedFrequency();
        ControllerTestAccess::scheduleYesterday(c,day);
        ControllerTestAccess::tick(c,midnight.toMSecsSinceEpoch());
        ControllerTestAccess::tick(c,midnight.toMSecsSinceEpoch()+10);
        auto jobs=c.settings()["recording.jobs"].toList();
        require(jobs.size()==2 && jobs.back().toMap()["state"]=="expired" && jobs.front().toMap()["state"]=="waiting"
             && ControllerTestAccess::deadline(c)==midnight.addSecs(120).toMSecsSinceEpoch(),"Overnight recovery missed or extended a pending window");
        c.toggleAudioRecording();
        require(c.recordingAudio() && !c.recordingProgress()["dailyActive"].toBool() && near(c.tunedFrequency(),original)
             && c.settings()["recording.jobs"].toList().front().toMap()["state"]=="conflict","Manual recording inherited temporary tuning");
        c.toggleAudioRecording(); c.stop();
        return QJsonObject{{"remaining_seconds",120},{"jobs",jobs.size()}};
    });
    report.run("UTC pass window survives restart, records until LOS and never replays", [&] {
        const auto profile=createProfile(profiles.path(),"pass-window"); const auto now=QDateTime::currentDateTimeUtc();
        auto stamp=[&](int seconds){return now.addSecs(seconds).toString(Qt::ISODateWithMs);};
        {
            AppController c(profile,logsFor(profile),nullptr,false); require(c.setRecordingDirectory(QUrl::fromLocalFile(profile)),"Cannot set pass folder");
            require(!c.scheduleUtcWindow(stamp(-10),stamp(-2),"100 MHz"),"Accepted expired window");
            require(c.scheduleUtcWindow(stamp(2),stamp(8),"100.025 MHz") && !c.running(),"Did not arm pass from standby");
            require(!c.scheduleUtcWindow(stamp(2),stamp(9),"100 MHz"),"Silently replaced first pass");
        }
        AppController c(profile,logsFor(profile),nullptr,false);
        require(!c.settings()["recording.once_start"].toString().isEmpty(),"Pass schedule lost on restart");
        require(pumpUntil([&]{return c.recordingIq();},6500) && c.recordingProgress()["onceActive"].toBool(),"AOS did not start recording");
        const auto file=c.recordingStatus();
        require(pumpUntil([&]{return !c.recordingIq() && !c.running();},6500),"LOS did not restore standby");
        require(std::abs(QDateTime::currentDateTimeUtc().msecsTo(now.addSecs(8)))<1000,"LOS deadline drifted");
        require(c.settings()["recording.once_start"].toString().isEmpty(),"Window was not consumed");
        return inspectRecording(file,2);
    });
    report.run("UDP decoder tap delivers little-endian mono PCM on loopback", [&] {
        const auto profile=createProfile(profiles.path(),"udp-decoder"); AppController c(profile,logsFor(profile),nullptr,false);
        QUdpSocket sink; require(sink.bind(QHostAddress::LocalHost,0),"Cannot bind UDP fixture");
        require(c.setDecoderPort(sink.localPort()),"Cannot route decoder audio"); c.start(); int received=0; bool signal=false;
        require(pumpUntil([&]{ while (sink.hasPendingDatagrams()) {
            auto n=sink.pendingDatagramSize(); require(n>0 && n<=960 && n%2==0,"Invalid datagram size"); QByteArray b(n,0);QHostAddress from;
            require(sink.readDatagram(b.data(),n,&from)==n && from.isLoopback(),"Unexpected datagram source");
            for(int i=0;i<n;i+=2) signal|=std::abs(int(qFromLittleEndian<qint16>(b.data()+i)))>10; received+=int(n/2);
        } return received>=960 && signal;},4000),"Missing decoder PCM");
        require(c.setDecoderPort(0),"Cannot disable UDP"); return QJsonObject{{"frames",received}};
    });
    report.run("EiBi cache survives rejected data and never replaces bandplan.json", [&] {
        const auto profile=createProfile(profiles.path(),"eibi"), csv=QDir(profile).filePath("table.csv"), cache=QDir(profile).filePath("broadcast-eibi.csv");
        const QByteArray table="kHz;Time;Days;ITU;Station;Lng;Target;Site;P;Start;Stop;\n6000;0000-2400;;G;Fixture;E;;/F-i;1;;;\n";
        writeBytes(csv,table); AppController c(profile,logsFor(profile),nullptr,false); c.setCenterFrequency(6e6);
        require(c.importBroadcastSchedule(QUrl::fromLocalFile(csv)) && readBytes(cache)==table,"Cannot cache EiBi fixture");
        const auto labels=c.spectrumBandLabels(); require(std::any_of(labels.begin(),labels.end(),[](auto& v){auto l=v.toMap()["name"].toString();return l.contains("Fixture") && l.contains("English") && l.contains("France");}),"On-air station, language or foreign relay missing");
        writeBytes(csv,"<html>not a schedule</html>"); require(!c.importBroadcastSchedule(QUrl::fromLocalFile(csv)) && readBytes(cache)==table,"Rejected update destroyed good cache");
        require(!QFileInfo::exists(QDir(profile).filePath("bandplan.json")),"Updated a user band plan");
        return QJsonObject{{"cached_bytes",table.size()}};
    });
    if (qEnvironmentVariableIsSet("SDRX_SHARP_PANEL_FIXTURE")) report.run("Upstream SDRSharp Frequency Manager WinForms panel loads and closes independently", [&] {
        const auto profile=createProfile(profiles.path(),"sharp-panel"); AppController c(profile,profile,nullptr,false);
        QFileInfo plugin(qEnvironmentVariable("SDRX_SHARP_PANEL_FIXTURE"));
        QString error, title;
        QObject::connect(&c,&AppController::errorOccurred,&c,[&](const QString& e){error=e;});
        QObject::connect(&c,&AppController::sharpStatusChanged,&c,[&]{if(c.sharpStatus()=="Frequency Manager") title=c.sharpStatus();});
        const bool wasSet=qEnvironmentVariableIsSet("SDRX_BRIDGE_PROBE"); const auto old=qgetenv("SDRX_BRIDGE_PROBE");
        qputenv("SDRX_BRIDGE_PROBE","1");
        const bool started=c.openSharpPanel(QUrl::fromLocalFile(plugin.absoluteFilePath()),QUrl::fromLocalFile(plugin.absolutePath()));
        const bool closed=started && pumpUntil([&]{return (!title.isEmpty() && c.sharpStatus().isEmpty()) || !error.isEmpty();},9000);
        if (wasSet) qputenv("SDRX_BRIDGE_PROBE",old); else qunsetenv("SDRX_BRIDGE_PROBE");
        require(closed && title=="Frequency Manager" && error.isEmpty(),title+" / "+error+" / "+c.sharpStatus());
        return QJsonObject{{"panel",title},{"assembly",plugin.fileName()}};
    });
    report.run("Nearby airport and repeater labels use receive frequencies and retain the last valid selection", [&] {
        const auto profile = createProfile(profiles.path(), "nearby");
        const QDir dir(profile);
        writeBytes(dir.filePath("nearby-airports.csv"), "ident,latitude_deg,longitude_deg,type,name\r\nAAA,0,179.99,small_airport,\"Field, A\"\r\nBBB,20,10,medium_airport,Far\r\n");
        writeBytes(dir.filePath("nearby-airport-frequencies.csv"), "airport_ident,type,frequency_mhz\nAAA,TWR,118.75\nBBB,TWR,121.9\n");
        writeBytes(dir.filePath("nearby-repeaters.json"), R"([{"callsign":"TEST","latitude":0,"longitude":179.98,"operational":1,"frequency":145270000,"offset":-600000,"mode":"FM"}])");
        NearbyStations local(profile, nullptr);
        auto select = [&](const QString& provider) {
            local.select(provider, 0, -179.99, 20, false);
            require(pumpUntil([&]{return !local.busy();}, 3000), "Local selection timed out");
        };
        select("OurAirports"); select("Hearham");
        require(local.labels(118750000,118750000).size()==1 && local.labels(145270000,145270000).size()==1 && local.view()["count"]==2, "Missing nearby RX labels");
        writeBytes(dir.filePath("nearby-repeaters.json"), "{}"); select("Hearham");
        require(!local.status().isEmpty() && local.view()["count"]==2, "An invalid update replaced valid markers");
        NearbyStations reopened(profile,nullptr); require(reopened.view()==local.view(), "Nearby snapshot did not survive restart");
        reopened.clear(); require(reopened.labels(0,1e9).isEmpty(), "Could not clear markers");
        return QJsonObject{{"overlays",2},{"crosses_date_line",true}};
    });
    if (qEnvironmentVariableIsSet("SDRX_TEST_NEARBY")) report.run("Live OurAirports and Hearham directories place nearby RX labels on the spectrum", [&] {
        const auto profile = createProfile(profiles.path(), "nearby-online");
        AppController c(profile,profile,nullptr,false);
        auto* local = c.nearbyStations(); QJsonObject counts;
        for (const auto& provider : {QString("OurAirports"), QString("Hearham")}) {
            local->select(provider,49.20,-123.18,50,true);
            require(pumpUntil([&]{return !local->busy();},490000),provider + " / " + local->status());
            const auto labels=local->labels(100e6,500e6); int count=0; QString example;
            for (const auto& val:labels) if(val.toMap()["provider"].toString()==provider) {++count; if(example.isEmpty()) example=val.toMap()["name"].toString();}
            require(count>0,provider+" / "+local->status()); counts[provider]=QJsonObject{{"count",count},{"sample",example}};
        }
        return counts;
    });
    if (qEnvironmentVariableIsSet("SDRX_TEST_CATALOGS")) report.run("Selected aircraft, vessel and satellite return typed live database records through Qt", [&] {
        const auto profile=createProfile(profiles.path(),"lookup-online"); AppController c(profile,profile,nullptr,false);
        c.fetchDownlinks(25544); require(pumpUntil([&]{return !c.satelliteCatalogBusy();},18000),"SatNOGS timed out");
        require(!c.satelliteDownlinks().empty(),c.satelliteCatalogStatus());
        c.lookupTarget("adsb","A6D27B","BAW123"); require(pumpUntil([&]{return !c.targetDetails()["busy"].toBool();},16000),"Aircraft lookup timed out");
        const auto air=c.targetDetails(); require(air["source"]=="adsbdb" && air["text"].toString().contains("N539GJ"),air["status"].toString());
        c.lookupTarget("ais","230629000",{}); require(pumpUntil([&]{return !c.targetDetails()["busy"].toBool();},16000),"Vessel lookup timed out");
        const auto sea=c.targetDetails(); require(sea["text"].toString().contains("57565 GT") && sea["id"]=="230629000",sea["status"].toString());
        QVariantMap orbit;
        QObject::connect(&c,&AppController::aptOrbitReady,&c,[&](unsigned,const QString&,const QVariantMap& result){ orbit=result; });
        c.fetchAptOrbit(33591,"2024-10-01T00:00:00Z");
        require(pumpUntil([&]{return !orbit.empty();},38000),"Historical orbit request timed out");
        require(orbit.value("tle").toString().startsWith("1 33591") && std::abs(orbit.value("ageDays").toDouble())<1,
                QString::fromUtf8(QJsonDocument::fromVariant(orbit).toJson(QJsonDocument::Compact)));
        const auto match=orbit; orbit.clear(); c.fetchAptOrbit(33591,"2024-10-01T00:00:00Z");
        require(orbit==match,"Historical orbit missing from local cache");
        return QJsonObject{{"orbit_age_days",orbit["ageDays"].toDouble()},{"downlinks",int(c.satelliteDownlinks().size())},{"aircraft",QJsonObject::fromVariantMap(air)},{"vessel",QJsonObject::fromVariantMap(sea)}};
    });
    if(qEnvironmentVariableIsSet("SDRX_TEST_EIBI_MIRROR")) report.run("opt-in live EiBi HTTPS mirror through Qt", [&]{
        const auto profile=createProfile(profiles.path(),"eibi-online"), cache=QDir(profile).filePath("broadcast-eibi.csv");
        AppController c(profile,logsFor(profile),nullptr,false); c.fetchBroadcastSchedule(true);
        const bool ok=pumpUntil([&]{return QFileInfo(cache).size()>10000;},22000);
        require(ok,c.scheduleStatus()); BroadcastSchedule db; const auto data=readBytes(cache); require(db.parse(data) && db.size()>100,"Downloaded body is not a schedule");
        return QJsonObject{{"bytes",data.size()},{"rows",db.size()},{"status",c.scheduleStatus()}};
    });
    report.run("recording inspector accepts real samples and padded metadata chunks", [&] {
        const QString profile = createProfile(profiles.path(), "valid-recording-inspection");
        QJsonArray recordings;
        for (int channels : {1, 2}) {
            const QString path = QDir(profile).filePath(QStringLiteral("%1-channels.wav").arg(channels));
            writeBytes(path, recordingFixture(channels, 24000));
            const auto details = inspectRecording(path, channels);
            require(near(details.value("seconds").toDouble(), 0.5, 1e-8), "RIFF duration is incorrect");
            require(details.value("chunks").toArray().first().toObject().value("id") == "JUNK",
                    "Padded metadata chunk was not recognized");
            if (channels == 2)
                require(near(details.value("center_frequency_hz").toDouble(), 100000000.0), "IQ frequency metadata is incorrect");
            recordings.append(details);
        }
        return QJsonObject{{"recordings", recordings}};
    });
    report.run("standard RTL-TCP carries signed negative tuner gains", [&] {
        QTcpServer server;
        require(server.listen(QHostAddress::LocalHost, 0), "Cannot listen for the negative-gain test");
        for (const qint32 gain : {-10, -99}) {
            RtlTcpSource source({"127.0.0.1", server.serverPort(), 250000, gain, 0, false}, 100000000.0);
            require(source.start() && pumpUntil([&] { return server.hasPendingConnections(); }), "Cannot connect to the RTL-TCP loopback");
            auto* peer = server.nextPendingConnection();
            peer->write(rtlHeader());
            require(pumpUntil([&] { return peer->bytesAvailable() >= 25; }), "Negative gain command did not arrive");
            const QByteArray command = peer->readAll().mid(10, 5);
            const auto expected = QByteArray::fromHex(gain == -10 ? "04fffffff6" : "04ffffff9d");
            require(command == expected && qFromBigEndian<qint32>(command.constData() + 1) == gain,
                    "0x04 did not preserve the signed tenths-of-a-dB value");
            require(source.setFrequencyCorrection(-7) && readLocalWire(*peer,5) == QByteArray::fromHex("05fffffff9"),
                    "A live PPM change did not reach the RTL-TCP server");
            source.stop();
        }
        return QJsonObject{{"signed_e4000_gain_tenths", -10}, {"signed_fc0012_gain_tenths", -99}};
    });

    report.run("recording inspector rejects empty truncated silent and non-finite samples", [&] {
        const QString profile = createProfile(profiles.path(), "invalid-recording-inspection");
        struct InvalidRecording { QString name; QByteArray bytes; int expectedChannels; };
        auto truncatedChunk = recordingFixture(1, 24000);
        truncatedChunk.chop(4);
        qToLittleEndian<quint32>(static_cast<quint32>(truncatedChunk.size() - 8),
                                reinterpret_cast<uchar*>(truncatedChunk.data() + 4));
        auto badFact = recordingFixture(1, 24000);
        qToLittleEndian<quint32>(1, reinterpret_cast<uchar*>(badFact.data() + badFact.indexOf("fact") + 8));
        const InvalidRecording examples[] = {
            {"header-only-audio", recordingFixture(1, 0), 1},
            {"header-only-IQ", recordingFixture(2, 0), 2},
            {"shorter-than-half-second", recordingFixture(1, 23999), 1},
            {"truncated-chunk", truncatedChunk, 1},
            {"silent-data", recordingFixture(1, 24000, 0.0f), 1},
            {"NaN-data", recordingFixture(1, 24000, std::numeric_limits<float>::quiet_NaN()), 1},
            {"infinite-IQ", recordingFixture(2, 24000, std::numeric_limits<float>::infinity()), 2},
            {"wrong-channels", recordingFixture(2, 24000), 1},
            {"wrong-fact-frames", badFact, 1}
        };
        QJsonArray rejected;
        for (const auto& example : examples) {
            const QString path = QDir(profile).filePath(example.name + ".wav");
            writeBytes(path, example.bytes);
            bool failed = false;
            try { inspectRecording(path, example.expectedChannels); }
            catch (const CheckFailure& failure) {
                failed = true;
                rejected.append(QJsonObject{{"name", example.name}, {"error", QString::fromUtf8(failure.what())},
                                             {"details", failure.details}});
            }
            require(failed, QStringLiteral("Invalid recording was accepted: %1").arg(example.name));
        }
        return QJsonObject{{"rejected_examples", rejected}};
    });

    struct FrequencyExample { const char* input; double expected; };
    const FrequencyExample valid[] = {
        {"6000 Hz", 6000.0}, {"125 kHz", 125000.0}, {"100.100 MHz", 100100000.0},
        {"100.100", 100100000.0}, {"100100000", 100100000.0}, {"0.1 GHz", 100000000.0},
        {" +1e2 mhz ", 100000000.0}, {"100_100_000 Hz", 100100000.0},
        {"1 Hz", 1.0}, {"9.999999999 GHz", 9999999999.0},
        {"95,500,000", 95500000.0}, {"9999", 9999000000.0}, {"10000", 10000.0}
    };
    for (const auto& item : valid) {
        report.run(QStringLiteral("parse valid: %1").arg(QString::fromLatin1(item.input)), [item] {
            double hz = 0;
            require(AppController::parseFrequency(QString::fromLatin1(item.input), &hz), "Valid frequency was rejected");
            require(near(hz, item.expected), QStringLiteral("Expected %1 Hz, got %2 Hz").arg(item.expected, 0, 'f', 3).arg(hz, 0, 'f', 3));
            return QJsonObject{{"actual_hz", hz}, {"expected_hz", item.expected}};
        });
    }
    const char* invalid[] = {"", "foo", "nan", "inf", "0 Hz", "-1 MHz", "10 GHz",
                             "1e300 GHz", "100 MHz garbage", "0.1 Hz", "95,5 MHz", "1__000",
                             "1,0_00", "1.23,456", "1e_3", "1000_ Hz"};
    for (const char* item : invalid) {
        const QString input = QString::fromLatin1(item);
        report.run(QStringLiteral("parse invalid: %1").arg(input), [input] {
            double hz = 123.0;
            require(!AppController::parseFrequency(input, &hz), "Invalid frequency was accepted");
            require(hz == 123.0, "Rejected input changed the output value");
            return QJsonObject{{"input", input}};
        });
    }

    report.run("remote addresses normalize DNS IPv4 IPv6 and preserve the Soapy filter", [&] {
        const QString profile = createProfile(profiles.path(), "remote-addresses");
        AppController controller(profile, logsFor(profile), nullptr, false);
        struct AddressExample { const char* input; const char* normalized; };
        const AddressExample examples[] = {
            {"radio.local", "tcp://radio.local:55132"},
            {"radio.local:55133", "tcp://radio.local:55133"},
            {"192.168.1.20", "tcp://192.168.1.20:55132"},
            {"tcp://127.0.0.1:55132", "tcp://127.0.0.1:55132"},
            {"TCP://RADIO.LOCAL:65535", "tcp://radio.local:65535"},
            {"  localhost:1  ", "tcp://localhost:1"},
            {"[::1]", "tcp://[::1]:55132"},
            {"[2001:db8::1]:55133", "tcp://[2001:db8::1]:55133"},
            {"tcp://[2001:db8::1]:55132", "tcp://[2001:db8::1]:55132"},
            {"2001:db8::1", "tcp://[2001:db8::1]:55132"}
        };
        QJsonArray accepted;
        for (const auto& example : examples) {
            const QString input = QString::fromLatin1(example.input);
            const QString expected = QString::fromLatin1(example.normalized);
            QString normalized;
            require(AppController::normalizeRemoteAddress(input, &normalized), QStringLiteral("Valid remote address rejected: %1").arg(input));
            require(normalized == expected, QStringLiteral("Unexpected normalized address: %1").arg(normalized));
            require(controller.applyRemoteAddress(input), "Controller rejected a normalized remote address");
            require(controller.remoteAddress() == expected
                        && controller.remoteFilter() == "driver=remote,remote=" + expected,
                    "Remote enumeration filter lost its canonical host, port or IPv6 brackets");
            accepted.append(QJsonObject{{"input", input}, {"normalized", normalized}, {"filter", controller.remoteFilter()}});
        }
        const QString before = controller.remoteAddress();
        const QString statusBefore = controller.deviceStatus();
        const QStringList devicesBefore = controller.deviceNames();
        const QStringList rejected = {
            "host:0", "host:65536", "host:-1", "host:abc", "host:", "tcp://",
            "udp://host:55132", "http://host:55132", "tcp://user@host:55132", "tcp://host/path", "tcp://host/",
            "tcp://host?query=1", "tcp://host#fragment", "host,driver=rtlsdr", "host=other",
            "bad host", "host\nname", "tcp://[::1", "[::1]:", "[::1]:65536",
            "256.1.1.1", "192.168.1.999", "1.2.3", "127.001.0.1", "-radio.local", "radio..local"
        };
        int errors = 0;
        QObject::connect(&controller, &AppController::errorOccurred, &controller, [&errors](const QString&) { ++errors; });
        for (const QString& input : rejected) {
            QString normalized = "unchanged";
            require(!AppController::normalizeRemoteAddress(input, &normalized), QStringLiteral("Invalid remote address accepted: %1").arg(input));
            require(normalized == "unchanged", "Rejected parser input modified the output address");
            const int oldErrors = errors;
            require(!controller.applyRemoteAddress(input), "Controller accepted invalid remote input");
            require(errors == oldErrors + 1 && controller.remoteAddress() == before,
                    "Rejected address did not preserve the previous selection and explain the error");
            require(controller.deviceStatus() == statusBefore && controller.deviceNames() == devicesBefore,
                    "Address validation unexpectedly refreshed hardware or network enumeration");
        }
        require(controller.applyRemoteAddress("") && controller.remoteAddress().isEmpty() && controller.remoteFilter().isEmpty(),
                "An empty address did not restore local device enumeration");
        return QJsonObject{{"accepted", accepted}, {"rejected_count", rejected.size()}, {"network_enumeration_requested", false}};
    });

    report.run("receive frequency uses requested absolute frequency", [&] {
        const QString profile = createProfile(profiles.path(), "frequency");
        AppController controller(profile, logsFor(profile));
        require(!controller.running() && !controller.audioRunning(), "Constructor started audio or reception");
        require(near(controller.centerFrequency(), 100000000.0), "Unexpected default center frequency");
        require(controller.applyTunedFrequency("100.100 MHz"), "In-band tune was rejected");
        require(near(controller.tunedFrequency(), 100100000.0), "Receive frequency retained the previous offset");
        require(near(controller.tunedOffset(), 100000.0), "Receive offset is incorrect");
        require(near(controller.centerFrequency(), 100000000.0), "In-band tune changed the center frequency");
        controller.setFreeTuning(false);
        require(!controller.applyTunedFrequency("101 MHz"), "Out-of-band offline tune was accepted");
        require(near(controller.tunedFrequency(), 100100000.0), "Rejected tune changed the receiver");
        return controllerState(controller);
    });

    report.run("demonstration tunes freely while fixed IQ requires explicit relabeling", [&] {
        const QString profile = createProfile(profiles.path(), "free-and-file-tuning");
        AppController controller(profile, logsFor(profile), nullptr, false);
        require(controller.freeTuning(), "A new demonstration does not enable free tuning by default");
        const double originalOffset = controller.tunedOffset();
        const double originalBandwidth = controller.bandwidthHz();
        const int originalMode = controller.demodIndex();
        require(controller.applyTunedFrequency("145.500 MHz"), "Demonstration rejected a frequency outside its old sample window");
        require(near(controller.tunedFrequency(), 145500000.0) && near(controller.tunedOffset(), originalOffset),
                "Free tuning failed to move the demonstration center while retaining the VFO offset");
        require(near(controller.centerFrequency(), 145500000.0 - originalOffset)
                    && near(controller.bandwidthHz(), originalBandwidth) && controller.demodIndex() == originalMode,
                "Free tuning changed the mode or channel bandwidth");
        controller.setFreeTuning(false);
        require(!controller.applyTunedFrequency("146 MHz") && near(controller.tunedFrequency(), 145500000.0),
                "Fixed demonstration tuning escaped its current IQ window");
        controller.setFreeTuning(true);
        const QString path = QDir(profile).filePath("fixed-iq.wav");
        const QByteArray samples = recordingFixture(2, 24000);
        writeBytes(path, samples);
        controller.loadWavFile(QUrl::fromLocalFile(path));
        require(controller.sourceIndex() == 1 && !controller.freeTuning(), "Recorded IQ inherited demonstration free tuning");
        const double recordedCenter = controller.centerFrequency();
        require(!controller.applyTunedFrequency("101.005 MHz") && near(controller.centerFrequency(), recordedCenter),
                "Recorded IQ silently changed its center to cover a nonexistent band");
        require(controller.applyCenterFrequency("101 MHz") && controller.applyTunedFrequency("101.005 MHz"),
                "Explicit center-frequency relabeling did not permit tuning inside the new labels");
        require(readBytes(path) == samples, "Changing an IQ frequency label modified its sample file");
        return controllerState(controller);
    });

    report.run("display settings and all eight modes", [&] {
        const QString profile = createProfile(profiles.path(), "display-and-modes");
        AppController controller(profile, logsFor(profile));
        controller.setZoom(8.0);
        controller.setViewOffset(1.0e9);
        controller.setPeakHold(true);
        const double limit = controller.sampleRate() * (1.0 - 1.0 / 8.0) * 0.5;
        require(near(controller.zoom(), 8.0) && near(controller.viewOffset(), limit), "Zoom or view bounds are incorrect");
        require(controller.peakHold(), "Peak hold setting was not retained");
        controller.setZoom(std::numeric_limits<double>::quiet_NaN());
        require(near(controller.zoom(), 8.0), "NaN changed the zoom setting");
        QJsonArray modes;
        for (const QString& mode : controller.demodModes()) {
            controller.selectMode(mode);
            require(controller.demodModes().value(controller.demodIndex()) == mode, "Mode selection did not take effect");
            require(std::isfinite(controller.bandwidthHz()) && controller.bandwidthHz() >= 100.0,
                    "Mode selected an invalid bandwidth");
            modes.append(QJsonObject{{"mode", mode}, {"bandwidth_hz", controller.bandwidthHz()}});
        }
        const QStringList builtin{"NFM", "AM", "WFM", "USB", "LSB", "CW", "DSB", "RAW"};
        require(controller.demodModes().mid(0, 8) == builtin, "The eight built-in modes must retain their previous indexes");
        return QJsonObject{{"modes", modes}, {"state", controllerState(controller)}};
    });

    report.run("both VFOs limit bandwidth to 80 percent of the source rate", [&] {
        const QString profile = createProfile(profiles.path(), "wide-bandwidth");
        AppController controller(profile, logsFor(profile), nullptr, false);
        controller.setRequestedSampleRate(2400000.0);
        controller.selectMode("WFM");
        require(near(controller.sampleRate(), 2400000.0) && near(controller.maxBandwidthHz(), 1920000.0),
                "The bandwidth range does not follow the active source sample rate");
        require(!controller.setSetting("demod.bandwidth_hz", 1920001.0)
                    && controller.setSetting("demod.bandwidth_hz", 1920000.0) && near(controller.bandwidthHz(), 1920000.0),
                "The WFM bandwidth boundary is not 1.92 MHz at 2.4 MSps");
        controller.setBandwidthHz(3000000.0);
        require(near(controller.bandwidthHz(), controller.maxBandwidthHz()), "Bandwidth exceeded the available sampled spectrum");
        controller.setRequestedSampleRate(240000.0);
        require(near(controller.maxBandwidthHz(), 192000.0) && controller.bandwidthHz() <= controller.maxBandwidthHz(),
                "Reducing the sample rate left an unavailable bandwidth selected");
        require(controller.setSetting("secondary.mode", "WFM")
                    && !controller.setSetting("secondary.bandwidth_hz", 192001.0)
                    && controller.setSetting("secondary.bandwidth_hz", 192000.0)
                    && near(controller.settings().value("secondary.bandwidth_hz").toDouble(), 192000.0),
                "The secondary receiver still uses a different bandwidth ceiling");
        return controllerState(controller);
    });

    report.run("bookmark export import recall and invalid import", [&] {
        const QString profile = createProfile(profiles.path(), "bookmarks");
        AppController controller(profile, logsFor(profile));
        addDemoBookmarks(controller);
        require(controller.bookmarks().size() == 4, "Could not create four bookmarks");
        const QVariantList expected = controller.bookmarks();
        const QString path = QDir(profile).filePath("bookmarks.json");
        require(controller.exportBookmarks(QUrl::fromLocalFile(path)), "Bookmark export failed");
        require(QJsonDocument::fromJson(readBytes(path)).object().value("bookmarks").toArray().size() == 4,
                "Exported JSON is missing bookmarks");
        while (!controller.bookmarks().isEmpty()) controller.removeBookmark(0);
        require(controller.importBookmarks(QUrl::fromLocalFile(path)), "Bookmark import failed");
        require(controller.bookmarks() == expected, "Bookmark round trip changed names, frequencies or modes");
        controller.recallBookmark(2);
        require(near(controller.tunedFrequency(), 100065000.0), "Recall selected the wrong frequency");
        require(controller.demodModes().value(controller.demodIndex()) == "USB", "Recall selected the wrong mode");
        const QString badPath = QDir(profile).filePath("bad-bookmarks.json");
        writeBytes(badPath, R"({"bookmarks":[{"name":"invalid","frequency":1000000000000,"mode":"USB"}]})");
        require(!controller.importBookmarks(QUrl::fromLocalFile(badPath)), "Invalid bookmark file was accepted");
        require(controller.bookmarks() == expected, "Rejected import changed existing bookmarks");
        return QJsonObject{{"bookmarks", QJsonArray::fromVariantList(controller.bookmarks())},
                           {"recall_state", controllerState(controller)}};
    });

    report.run("CSV memories preserve quoted names and reject an invalid batch atomically", [&] {
        const QString profile = createProfile(profiles.path(), "csv-memories");
        AppController c(profile, logsFor(profile), nullptr, false);
        const auto csv = QUrl::fromLocalFile(QDir(profile).filePath("stations.CSV"));
        require(c.saveBookmark(-1, "电台, \"A\"\n副台", "本地, 测试", "100 MHz", "-2500", "USB", "2700", false, false), "Cannot prepare a CSV bookmark");
        const auto expected = c.bookmarks();
        require(c.exportBookmarks(csv), "Could not export CSV");
        c.removeBookmark(0);
        require(c.importBookmarks(csv) && c.bookmarks() == expected, "Quoted UTF-8 CSV did not round trip");
        writeBytes(csv.toLocalFile(), QByteArray::fromHex("efbbbf") + "frequency,name\n100025000,NFM\n");
        require(c.importBookmarks(csv) && c.bookmarks().size() == expected.size() + 1, "CSV BOM or reordered header rejected");
        const auto before = c.bookmarks();
        for (const auto bad : {"name,frequency\r\ngood,12345\r\nbad,nope\r\n", "name,frequency\n\"unterminated,12345", "name,name\na,b"}) {
            writeBytes(csv.toLocalFile(), bad);
            require(!c.importBookmarks(csv) && c.bookmarks() == before, "Bad CSV changed existing memories");
        }
        return QJsonObject{{"restored", QJsonArray::fromVariantList(expected)}};
    });

    report.run("overview follows the source and preserves explicit viewport settings on reopen", [&] {
        const QString profile = createProfile(profiles.path(), "overview-zoom");
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            require(near(c.sampleRate() / c.zoom(), 8e6) && near(c.viewOffset(), 0)
                        && !c.settings().value("secondary.enabled").toBool(), "A new profile must open on the overview with A only");
            c.setRequestedSampleRate(10e6);
            require(near(c.zoom(), 1) && near(c.sampleRate() / c.zoom(), 10e6), "Overview cropped a wide source");
            c.setRequestedSampleRate(2.4e6);
            require(near(c.zoom(), 0.3), "Overview did not follow the narrower input");
            require(c.setSetting("display.zoom", 0.6), "Sub-unity zoom rejected");
            c.setViewOffset(2e6);
            require(near(c.viewOffset(), 800000), "Panning the overview lost the sampled region");
            c.setViewOffset(200000);
            c.saveNow();
        }
        AppController c(profile, logsFor(profile), nullptr, false);
        require(near(c.zoom(), 0.6) && near(c.viewOffset(), 200000), "Sub-unity zoom/pan did not survive a reopen");
        const double anchor = c.viewOffset() + 0.1 * c.sampleRate() / c.zoom();
        c.zoomAt(0.75, 0.6);
        require(near(c.viewOffset() + 0.1 * c.sampleRate() / c.zoom(), anchor), "Overview zoom shifted the cursor frequency");
        c.setZoom(1.0);
        require(near(c.viewOffset(), 0), "IQ full width did not center the window");
        return controllerState(c);
    });

    report.run("source rate changes clamp the visible frequency window", [&] {
        const QString profile = createProfile(profiles.path(), "source-view-bounds");
        AppController controller(profile, logsFor(profile));
        controller.setRequestedSampleRate(3200000.0);
        controller.setZoom(8.0);
        controller.setViewOffset(1000000.0);
        require(near(controller.viewOffset(), 1000000.0), "High-rate view setup failed");
        controller.setRequestedSampleRate(240000.0);
        require(near(controller.viewOffset(), 105000.0), "Lower sample rate left the view outside the IQ span");
        const QString path = QDir(profile).filePath("48k-iq.wav");
        writeBytes(path, recordingFixture(2, 24000));
        controller.loadWavFile(QUrl::fromLocalFile(path));
        require(near(controller.sampleRate(), 48000.0), "Fixture did not switch the source sample rate");
        require(near(controller.zoom(), 8.0) && near(controller.viewOffset(), 21000.0),
                "File-source switch did not retain zoom and constrain the view");
        controller.setZoom(1.0);
        require(near(controller.viewOffset(), 0.0), "Full span retained a nonzero view offset");
        return controllerState(controller);
    });

    report.run("custom band plans import tune export reject atomically and persist clearing", [&] {
        const QString profile = createProfile(profiles.path(), "custom-band-plan");
        const QString importedPath = QDir(profile).filePath("input-bands.json");
        const QString exportedPath = QDir(profile).filePath("exported-bands.json");
        writeBytes(importedPath, R"({"format":"SDRX band plan","version":1,"bands":[{"start":145400000,"end":145600000,"name":"Test receive band","mode":"NFM","bandwidth":12500,"step":12500}]})");
        QVariantList expected;
        {
            AppController controller(profile, logsFor(profile), nullptr, false);
            require(controller.bandPlan().isEmpty() && !controller.spectrumBandLabels().isEmpty()
                        && controller.spectrumBandLabels().first().toMap().value("index").toInt() == -1,
                    "New profiles should have display-only reference labels and no custom presets");
            require(controller.importBandPlan(QUrl::fromLocalFile(importedPath)) && controller.bandPlan().size() == 1,
                    "Valid custom band plan did not import");
            expected = controller.bandPlan();
            require(controller.spectrumBandLabels().first() == expected.first() && controller.spectrumBandLabels().size() > 1
                    && controller.describeBand(145500000).contains("Test receive band"), "Band overlay lost a custom or reference layer");
            require(controller.selectBand(0) && near(controller.tunedFrequency(), 145500000.0)
                        && near(controller.bandwidthHz(), 12500.0) && near(controller.frequencyStep(), 12500.0)
                        && controller.demodModes().value(controller.demodIndex()) == "NFM",
                    "Band selection did not apply its midpoint, mode, bandwidth and step");
            require(!controller.selectBand(-1) && !controller.selectBand(1), "Invalid band indices were accepted");
            require(controller.exportBandPlan(QUrl::fromLocalFile(exportedPath)), "Custom band plan export failed");
            const auto exported = QJsonDocument::fromJson(readBytes(exportedPath)).object();
            require(exported.value("format").toString() == "SDRX band plan" && exported.value("bands").toArray().size() == 1,
                    "Band plan export lost its schema or entries");
            writeBytes(importedPath, R"({"format":"SDRX band plan","version":1,"bands":[{"start":145600000,"end":145400000,"name":"Invalid range","mode":"NFM","bandwidth":12500}]})");
            int errors = 0;
            QObject::connect(&controller, &AppController::errorOccurred, &controller, [&errors](const QString&) { ++errors; });
            require(!controller.importBandPlan(QUrl::fromLocalFile(importedPath)) && errors == 1 && controller.bandPlan() == expected,
                    "Malformed import replaced the existing band plan or did not explain its failure");
            controller.saveNow();
        }
        {
            AppController restored(profile, logsFor(profile), nullptr, false);
            require(restored.bandPlan() == expected, "Custom band plan did not survive reopening");
            restored.clearBandPlan();
            require(restored.bandPlan().isEmpty(), "Clear did not remove the custom band plan");
        }
        AppController empty(profile, logsFor(profile), nullptr, false);
        require(empty.bandPlan().isEmpty() && !empty.spectrumBandLabels().isEmpty(),
                "A cleared custom plan should retain only the built-in reference overlay");
        return QJsonObject{{"exported_entries", 1}, {"cleared_entries_after_reopen", empty.bandPlan().size()}};
    });

    report.run("custom hardware-scale sample rates are not capped at 20 MHz", [&] {
        const QString profile = createProfile(profiles.path(), "custom-sample-rate");
        AppController controller(profile, logsFor(profile));
        require(controller.applySampleRate("30.72 MSa/s"), "30.72 MSa/s was rejected");
        require(near(controller.requestedSampleRate(), 30720000.0), "Custom sample rate was silently clamped");
        require(!controller.applySampleRate("101M"), "Sample rate over the configured safety bound was accepted");
        require(near(controller.requestedSampleRate(), 30720000.0), "Rejected rate changed the source");
        require(controller.applySampleRate("240 kSa/s"), "Could not restore a low-rate demonstration");
        return controllerState(controller);
    });

    report.run("IQ recording accepts an out-of-window preset while free tuning", [&] {
        const QString profile = createProfile(profiles.path(), "recording-band-selection");
        writeBytes(QDir(profile).filePath("config.toml"),
            QByteArray("recording_directory = '") + QDir(profile).filePath("recordings").toUtf8() + "'\n");
        AppController controller(profile, logsFor(profile), nullptr, false);
        const QString bandPath = QDir(profile).filePath("bands.json");
        writeBytes(bandPath, R"({"format":"SDRX band plan","version":1,"bands":[{"start":145400000,"end":145600000,"name":"Outside recorded IQ","mode":"USB","bandwidth":2700,"step":100}]})");
        require(controller.importBandPlan(QUrl::fromLocalFile(bandPath)), "Recording protection test could not import a band");
        controller.selectMode("NFM");
        controller.setBandwidthHz(12500.0);
        controller.setFrequencyStep(1000.0);
        controller.toggleIqRecording();
        require(controller.recordingIq(), "Recording protection test could not start IQ recording");
        const double center = controller.centerFrequency();
        int errors = 0;
        QObject::connect(&controller, &AppController::errorOccurred, &controller, [&errors](const QString&) { ++errors; });
        require(controller.selectBand(0) && errors == 0 && controller.recordingIq(), "Recording rejected RF retune");
        require(!near(controller.centerFrequency(), center) && near(controller.tunedFrequency(), 145500000.0)
                    && controller.demodModes().value(controller.demodIndex()) == "USB"
                    && near(controller.bandwidthHz(), 2700.0) && near(controller.frequencyStep(), 100.0), "Retuned preset was not applied");
        controller.toggleIqRecording();
        controller.stop();
        return controllerState(controller);
    });

#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    report.run("known carrier power reference measures, persists and rejects interrupted acquisitions", [&] {
        selftest::registration();
        const QString profile = createProfile(profiles.path(), "power-reference");
        writeBytes(QDir(profile).filePath("config.toml"),
            "schema_version=3\n[source]\ntype='soapy'\ndevice_args='driver=sdrx_controller_test,profile=calibration,serial=CAL-1'\n"
            "center_frequency=100000000.0\nsoapy_sample_rate=240000.0\nhardware_agc=false\nrtl_agc=false\n"
            "[demod]\nmode='AM'\nbandwidth_hz=10000.0\noffset_hz=24000.0\n");
        double measured = 0;
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            c.start();
            require(pumpUntil([&] { return c.receiveReady() && c.activeMeter().value("referenceDb").toDouble() > -40; }),
                    "Calibration tone did not reach the channel meter");
            require(near(c.activeFrequency(), 100024000) && c.powerCalibration().value("available").toBool(), "Reference profile unavailable");
            require(c.measurePowerReferenceWithDetails(-58,{{"source","fixture"},{"environment","lab"},{"loss",2.0},{"uncertainty",.25},{"days",30}})
                    && !c.measurePowerReference(-55), "Acquisition did not exclude overlapping measurements");
            require(pumpUntil([&] { return !c.powerCalibration().value("measuring").toBool(); }, 6500), "Reference acquisition timed out");
            measured = c.powerCalibration().value("offset").toDouble();
            require(c.powerCalibration().value("points").toInt() == 1 && near(measured, -60 - 20*std::log10(0.125), .08),
                    "Saved correction disagrees with the injected carrier amplitude");
            const auto rows = c.powerReferencePoints();
            require(rows.size() == 1 && rows.first().toMap().value("hz").toLongLong() == 100024000 &&
                    near(rows.first().toMap().value("offset").toDouble(), measured), "Settings omitted the saved reference point");
            auto acquired=rows.first().toMap();
            require(acquired["samples"].toLongLong()==qRound64(2*acquired["rate"].toDouble()) &&
                    acquired["samples"].toLongLong()>0 && acquired["variance"].toDouble()>=0 &&
                    acquired["source"].toString()=="fixture" && acquired["uncertainty"].toDouble()==.25 &&
                    acquired["loss"].toDouble()==2 && !acquired["expires"].toString().isEmpty(),"Reference provenance or integration length missing");
            int interrupted = 0;
            QObject::connect(&c, &AppController::errorOccurred, &c, [&](const QString&) { ++interrupted; });
            require(c.measurePowerReference(-35), "Could not remeasure a point");
            const auto offset = c.tunedOffset();
            c.setTunedOffset(offset+1000);
            require(!c.powerCalibration().value("matched").toBool(), "Power correction extrapolated to an unmeasured frequency");
            c.setTunedOffset(offset);
            require(interrupted == 1 && !c.powerCalibration().value("measuring").toBool(), "A transient retune did not cancel acquisition");
            require(c.measurePowerReference(-30), "Could not start stop-interruption check");
            c.stop();
            require(interrupted == 2 && !c.powerCalibration().value("measuring").toBool(), "Stopping left a measurement active");
            c.setHardwareAgc(true);
            require(!c.powerCalibration().value("available").toBool() && !c.measurePowerReference(-60), "Hardware AGC accepted a reference");
            c.setHardwareAgc(false);
        }
        AppController reopened(profile, logsFor(profile), nullptr, false);
        const auto curve = reopened.powerCalibration();
        require(curve.value("matched").toBool() && curve.value("points").toInt() == 1 && near(curve.value("offset").toDouble(), measured),
                "Reference was lost or overwritten across reopen");
        reopened.clearPowerReferences();
        require(!reopened.powerCalibration().value("matched").toBool(), "Cleared curve still matched");
        return QJsonObject{{"input_dbm", -60}, {"tone_dbfs", 20*std::log10(0.125)}, {"offset_db", measured}};
    });
    report.run("hardware rate requests survive readback rebuild and device changes", [&] {
        selftest::registration();
        const QString profile = createProfile(profiles.path(), "hardware-readback");
        writeBytes(QDir(profile).filePath("config.toml"),
            "schema_version = 2\n[source]\ntype = 'soapy'\n"
            "device_args = 'driver=sdrx_controller_test,profile=full'\n"
            "sample_rate = 30720000.0\nhardware_agc = true\ndevice_ppm = 1.7\n");
        {
            AppController controller(profile, logsFor(profile), nullptr, false);
            require(near(controller.requestedSampleRate(), 30720000.0) && near(controller.sampleRate(), 30719984.0),
                    "Actual driver rate overwrote the reusable requested rate");
            require(controller.hardwareAgc() && near(controller.devicePpm(), 2.0), "Initial hardware controls were not read back");
            require(controller.applySampleRate("6M"), "Valid discrete rate was rejected after quantization");
            require(near(controller.requestedSampleRate(), 6000000.0) && near(controller.sampleRate(), 5999984.0),
                    "Rate rebuild did not retain separate requested and actual rates");
            controller.setZoom(8.0); controller.setViewOffset(1e9);
            require(near(controller.viewOffset(), controller.sampleRate() * 0.4375, 1e-6),
                    "Hardware view used requested rate instead of actual readback");
            require(controller.applySampleRate("30.72 MSa/s"), "Could not rebuild the original supported rate");
            require(controller.applyTunedFrequency("150.000043 MHz")
                        && near(controller.tunedFrequency(), 150000043.0, .001)
                        && near(controller.centerFrequency(), 150000000.0, .001)
                        && near(controller.tunedOffset(), 43.0, .001),
                    "Hardware free tuning did not compensate the quantized LO with its channel offset");
            controller.setDeviceGain(20.3); controller.setDevicePpm(-1.7);
            require(near(controller.deviceGain(), 20.5) && near(controller.devicePpm(), -2.0),
                    "Controller displayed requested controls instead of quantized hardware readback");
            const auto check=controller.receiverCheck();
            require(check["quantized"].toBool() && near(check["requestedCenterHz"].toDouble(),150000043)
                    && near(check["loHz"].toDouble(),150000000) && near(check["offsetHz"].toDouble(),43)
                    && near(check["upperHz"].toDouble()-check["lowerHz"].toDouble(),controller.activeBandwidth()),
                    "Receiver check omitted readback evidence");
            const auto file=QDir(profile).filePath("rx-summary.json");
            require(controller.saveReceiverCheck(QUrl::fromLocalFile(file)) &&
                    !controller.saveReceiverCheck(QUrl::fromLocalFile(file)), "Receiver check replaced an existing file");
            const auto bytes=readBytes(file);
            require(!bytes.contains("profile=full") && !bytes.contains(profile.toUtf8()) &&
                    !bytes.contains("serial") && QJsonDocument::fromJson(bytes).isObject(),"Receiver summary leaked device arguments");
            require(controller.applyDeviceArguments("driver=sdrx_controller_test,profile=basic"),
                    "Switching to hardware without AGC/PPM retained unsupported old-device controls");
            require(!controller.hardwareAgc() && near(controller.devicePpm(), 0.0)
                        && !controller.hardwareAgcSupported() && !controller.devicePpmSupported(),
                    "Device change did not clear controls unavailable on the new hardware");
            int errors = 0;
            QObject::connect(&controller, &AppController::errorOccurred, &controller, [&errors](const QString&) { ++errors; });
            controller.setHardwareAgc(true); controller.setDevicePpm(3.0);
            require(errors == 2 && !controller.hardwareAgc() && near(controller.devicePpm(), 0.0),
                    "Explicit unsupported hardware controls were silently accepted");
            controller.saveNow();
        }
        AppController restored(profile, logsFor(profile), nullptr, false);
        require(near(restored.requestedSampleRate(), 30720000.0) && near(restored.sampleRate(), 30719984.0),
                "Saved requested rate could not reopen the quantizing hardware driver");
        require(!restored.audioRunning() && !restored.running(), "Hardware regression opened an audio device or reception stream");
        return controllerState(restored);
    });
    report.run("Soapy retunes, gain and PPM validate readback and roll back as one operation", [&] {
        using selftest::RxFault;
        selftest::registration();
        const auto profile=createProfile(profiles.path(),"rollback");
        AppController c(profile,profile,nullptr,false);
        require(c.applyDeviceArguments("driver=sdrx_controller_test,profile=staged"),"No staged device");
        c.setSourceIndex(2); c.setHardwareAgc(false);
        c.setCenterFrequency(100000000); c.setDeviceGain(12); c.setDevicePpm(1);
        c.setZoom(4); c.setViewOffset(10000);
        require(c.setSetting("secondary.enabled",true),"Cannot open secondary");
        const auto mode=c.activeModeName();
        const double view=c.viewOffset(),tune=c.tunedFrequency(),bw=c.bandwidthHz(),center=c.centerFrequency();
        const auto vfos=c.vfos();
        QString error;
        QObject::connect(&c,&AppController::errorOccurred,&c,[&](const QString& s){error=s;});
        for (auto fault:{RxFault::Nonfinite,RxFault::OutOfRange,RxFault::Throw}) {
            selftest::loFault=fault; c.setCenterFrequency(145e6);
            require(c.centerFrequency()==center && selftest::actualLo==center && c.vfos()==vfos,"LO was not restored");
            selftest::ppmFault=fault; c.setDevicePpm(8);
            require(c.devicePpm()==1 && selftest::actualPpm==1,"PPM was not restored");
            selftest::gainFault=fault; c.setDeviceGain(26);
            require(c.deviceGain()==12 && selftest::actualGain==12,"Gain stages were not restored");
            const auto panel=c.devicePanel();
            selftest::stageFault=fault;
            require(!c.applyDeviceGainStage("LNA",24) && c.deviceGain()==12 && selftest::actualGain==12 &&
                    c.devicePanel()==panel,"Individual gain stage was not rolled back");
            selftest::agcFault=fault; c.setHardwareAgc(true);
            require(!c.hardwareAgc() && !selftest::actualAgc && c.deviceGain()==12 && selftest::actualGain==12,
                    "Automatic gain mode changed on a failed readback");
        }
        selftest::loFault=RxFault::Offset;
        require(!ControllerTestAccess::preset(c,145e6,"LSB",2500) && c.vfos()==vfos && c.activeModeName()==mode &&
            c.tunedFrequency()==tune && c.bandwidthHz()==bw && c.viewOffset()==view && selftest::actualLo==center,
            "Out-of-window readback partially committed a preset");
        c.start(); require(c.running(),"Mock source did not start");
        selftest::loFault=RxFault::FailRollback; c.setCenterFrequency(145e6);
        require(!c.running() && error.contains("回滚失败") && c.centerFrequency()==center,"Unverified rollback kept streaming");
        c.start(); require(c.running() && c.centerFrequency()==center,"Cannot reopen the last verified profile"); c.stop();
        return QJsonObject{{"readback_failures",15},{"unusable_lo",1},{"failed_rollback",1}};
    });
    report.run("manual total gain recalls by device and local band across a restart", [&] {
        selftest::registration();
        const QString profile = createProfile(profiles.path(), "band-gain");
        const QString args = "driver=sdrx_controller_test,profile=staged";
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            c.setSourceIndex(2);
            require(c.applyDeviceArguments(args), "Mock radio not ready");
            c.setHardwareAgc(false);
            require(c.setSetting("source.remember_band_gain", true), "Gain memory unavailable");
            c.setCenterFrequency(100000000); c.setDeviceGain(12);
            c.setCenterFrequency(145000000); c.setDeviceGain(26);
            selftest::gainFault=selftest::RxFault::Nonfinite;
            c.setCenterFrequency(100000000);
            require(c.centerFrequency()==145000000 && c.deviceGain()==26 && selftest::actualGain==26 && selftest::actualLo==145000000,
                    "Failed band recall partially committed LO or gain");
            c.setCenterFrequency(100000000);
            require(near(c.deviceGain(), 12), "Broadcast band gain was not restored");
            c.saveNow();
        }
        AppController c(profile, logsFor(profile), nullptr, false);
        c.setCenterFrequency(145000000);
        require(near(c.deviceGain(), 26), "Second band gain did not survive restart");
        return QJsonObject{{"first_gain_db", 12}, {"second_gain_db", c.deviceGain()}};
    });
    report.run("Soapy controls follow driver capabilities and retain actual readback after rejections", [&] {
        selftest::registration();
        const QString profile = createProfile(profiles.path(), "hardware-capabilities");
        const QString staged = "driver=sdrx_controller_test,profile=staged";
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            c.setSourceIndex(2);
            require(c.applyDeviceArguments(staged), "Staged receiver failed to select a supported rate");
            auto panel = [&] { return c.property("devicePanel").toMap(); };
            require(panel().value("customRate").toBool() && panel().value("isOpen").toBool()
                        && panel().value("antennas").toStringList().size() == 3
                        && panel().value("gainStages").toList().size() == 2 && c.biasTeeSupported(),
                    "Driver-reported antenna, rate or gain metadata is missing");
            require(c.applySampleRate("2.4M") && near(c.sampleRate(), 2399984), "Custom stepped rate did not apply");
            require(!c.applySampleRate("2.45M") && !c.applySampleRate("4M")
                        && panel().value("isOpen").toBool() && near(c.requestedSampleRate(), 2400000),
                    "Rejected sample rate left the previous source closed or corrupted its request");
            require(c.applyDeviceAntenna("RX B") && !c.applyDeviceAntenna("拒绝测试端口")
                        && panel().value("antenna").toString() == "RX B", "Rejected antenna selection did not keep RX B");
            require(c.applyDeviceBandwidth("500 kHz") && !c.applyDeviceBandwidth("250 kHz")
                        && !c.applyDeviceBandwidth("1200000") && near(panel().value("bandwidth").toDouble(), 480000),
                    "Hardware bandwidth did not validate the range step, apply readback, or roll back refusal");
            require(c.applyDeviceGainStage("LNA", 7.0) && !c.applyDeviceGainStage("VGA", 100)
                        && near(panel().value("gainStages").toList().front().toMap().value("value").toDouble(), 8),
                    "Gain stage rounding or bounds were not respected");
            c.setHardwareAgc(true);
            require(!c.applyDeviceGainStage("LNA", 16), "Manual gain stage was accepted in AGC mode");
            c.setHardwareAgc(false);
            require(c.setSetting("source.bias_tee", true), "Advertised Bias-T was unavailable");
            c.setDemoIndex(2);
            c.setSourceIndex(2);
            require(panel().value("isOpen").toBool() && near(c.requestedSampleRate(), 2400000), "Demo changed the requested hardware rate");
            c.saveNow();
        }
        AppController c(profile, logsFor(profile), nullptr, false);
        auto panel = [&] { return c.property("devicePanel").toMap(); };
        require(panel().value("antenna").toString() == "RX B" && near(panel().value("bandwidth").toDouble(), 480000)
                    && near(panel().value("gainStages").toList().front().toMap().value("value").toDouble(), 8),
                "Antenna, requested bandwidth or gain stage was lost on reopen");
        require(c.applyDeviceArguments("driver=sdrx_controller_test,profile=rtl")
                    && c.directSamplingSupported() && !c.offsetTuningSupported()
                    && !c.settings().value("source.bias_tee").toBool() && panel().value("gainStages").toList().isEmpty(),
                "The R820T profile leaked staged controls or exposed unavailable offset tuning");
        require(!c.setSetting("source.direct_sampling", 1) && c.setSetting("source.direct_sampling", 2)
                    && near(c.centerFrequency(), 28800000), "Direct sampling ignored the mode choices or new RF range");
        c.start();
        require(c.running() && !c.setSetting("source.direct_sampling", 0)
                    && !c.applySampleRate("1024k") && !c.applyDeviceArguments(staged),
                "Streaming allowed a change that requires a stopped receiver");
        c.stop();
        require(c.applyDeviceArguments("driver=sdrx_controller_test,profile=fixed")
                    && !panel().value("customRate").toBool() && !c.devicePpmSupported() && !c.deviceGainSupported()
                    && c.deviceSampleRates().size() == 1 && near(c.sampleRate(), 768000) && near(c.centerFrequency(), 28800000),
                "Fixed-rate HF receiver did not land on compatible settings or hide unsupported controls");
        require(!c.applyDeviceAntenna("RX B") && !c.applyDeviceBandwidth("500k"), "Previous device settings were accepted on the fixed-rate radio");
        return QJsonObject{{"profiles", QJsonArray{"stepped multi-stage", "R820T", "fixed-rate HF"}},
                            {"fixed_rate", c.sampleRate()}, {"requested_bandwidth_before_switch", 500000}};
    });
#endif

    report.run("audio output and A/B route choices validate and restore", [&] {
        const QString profile = createProfile(profiles.path(), "audio-routes");
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            c.refreshAudioOutputs();
            require(!c.audioOutputs().isEmpty() && c.audioOutputs().front().toMap().value("id").toString().isEmpty(),
                    "Audio devices did not include the system default");
            require(c.settings()["recording.audio_route"] == "A" && !c.setSetting("recording.audio_route", "B")
                    && !c.setSetting("recording.audio_route", "mix") && !c.setSetting("audio.monitor_route", "B"),
                    "A single VFO offered an unavailable audio route");
            require(c.addVfo() == 1, "Cannot add VFO B for audio routing");
            require(!c.setSetting("audio.output_id", "absent-sdrx-audio-test-device")
                        && c.setSetting("audio.output_id", "") && c.setSetting("audio.monitor_route", "B")
                        && c.setSetting("recording.audio_route", "A") && !c.setSetting("recording.audio_route", "invalid"),
                    "Audio preference setter did not validate devices and routes");
            c.saveNow();
        }
        AppController restored(profile, logsFor(profile), nullptr, false);
        require(restored.settings().value("audio.monitor_route").toString() == "B"
                    && restored.settings().value("recording.audio_route").toString() == "A",
                "Monitor and recording routes did not persist independently");
        return QJsonObject{{"monitor", "B"}, {"recording", "A"}};
    });

    report.run("scan dwell expires on pending stale or unconfirmed observations", [&] {
        ScanPolicy policy;
        using D=ScanPolicy::Decision;
        auto tick=[&](int now,bool fresh,bool open,bool pending=false) {
            return policy.observe(now,pending,fresh,open,1000,100,60);
        };
        policy.reset(0);
        require(tick(40,true,true,true)==D::Waiting && tick(100,true,true,true)==D::Unresolved,"Pending tune stalled scan");
        policy.reset(0);
        require(tick(20,true,true)==D::Waiting && tick(100,false,true)==D::Unresolved,"Stale signal held scan");
        policy.reset(0);
        tick(20,true,true); tick(80,true,false);
        require(tick(100,true,true)==D::Unresolved,"Unconfirmed candidate");
        policy.reset(0);
        tick(20,true,true); tick(80,true,false);
        require(tick(100,true,false)==D::Advance,"Valid quiet channel");
        policy.reset(0);
        tick(20,true,false); tick(80,true,true);
        require(tick(100,true,true)==D::Holding && tick(200,false,true)==D::Unresolved,"Stalled receiver held scan");
        return QJsonObject{{"dwell_ms",100}};
    });

    report.run("scan timing settles hangs resumes and caps continuous signals", [&] {
        ScanPolicy policy;
        policy.reset(100);
        require(!policy.shouldAdvance(999, true) && !policy.holding(), "Previous channel signal contaminated the settling period");
        require(policy.shouldAdvance(1000, false), "Quiet channel did not advance after dwell");
        policy.reset(0);
        require(!policy.shouldAdvance(900, true) && policy.holding(), "Signal did not hold the scan");
        require(!policy.shouldAdvance(10899, true), "Signal hold ended before its maximum");
        require(policy.shouldAdvance(10900, true), "Continuous signal held indefinitely");
        policy.reset(0);
        require(!policy.shouldAdvance(900, true), "Signal was not retained");
        require(!policy.shouldAdvance(1800, true), "Active signal released too early");
        require(!policy.shouldAdvance(4499, false), "Hang time ended too early");
        require(policy.shouldAdvance(4500, false), "Scan did not resume after signal loss");
        policy.reset(0);
        require(!policy.shouldAdvance(900, true, 1000), "Short maximum hold started incorrectly");
        require(!policy.shouldAdvance(1899, false, 1000), "Short maximum hold ended too early");
        require(policy.shouldAdvance(1900, false, 1000), "Hang time exceeded the configured maximum");
        policy.reset(0);
        require(!policy.shouldAdvance(900, true, 3000), "Intermittent signal setup failed");
        require(!policy.shouldAdvance(1800, false, 3000), "Intermittent signal prematurely advanced");
        require(!policy.shouldAdvance(2700, true, 3000), "Returned signal prematurely advanced");
        require(policy.shouldAdvance(3900, true, 3000), "Returning signal reset the absolute hold limit");
        return QJsonObject{{"dwell_ms", ScanPolicy::dwellMs}, {"hang_ms", ScanPolicy::hangMs}, {"default_max_hold_ms", 10000}};
    });

    report.run("bookmark scanning skips unavailable channels and stops for IQ recording", [&] {
        const QString profile = createProfile(profiles.path(), "bookmark-scanning");
        writeBytes(QDir(profile).filePath("config.toml"),
            QByteArray("recording_directory = '") + QDir(profile).filePath("recordings").toUtf8() + "'\n");
        AppController controller(profile, logsFor(profile), nullptr, false);
        controller.setFreeTuning(false);
        controller.setRequestedSampleRate(3200000.0);
        controller.setTunedOffset(500000.0); controller.addBookmark("outside the later source");
        controller.setRequestedSampleRate(240000.0);
        controller.setTunedOffset(-50000.0); controller.addBookmark("first available");
        controller.setTunedOffset(25000.0); controller.addBookmark("second available");
        controller.setScanning(true);
        require(controller.scanning() && near(controller.tunedOffset(), -50000.0), "Scan did not skip out-of-band bookmark");
        require(!controller.audioRunning(), "Headless scan started an audio device");
        controller.skipScan();
        require(near(controller.tunedOffset(), 25000.0), "Skip did not advance to the next bookmark");
        controller.skipScan();
        require(near(controller.tunedOffset(), -50000.0), "Bookmark scan did not wrap");
        controller.toggleIqRecording();
        require(controller.recordingIq() && controller.scanning(), "Manual recording interrupted the scan");
        require(controller.setSetting("audio.latency_ms", 200) && controller.setSetting("audio.latency_ms", 20)
                && controller.settings()["audio.latency_ms"].toInt()==20 && controller.running() && controller.recordingIq(),
                "Live playback latency change interrupted recording or RF reception");
        controller.setScanning(false); controller.setScanning(true);
        require(controller.scanning() && controller.recordingIq(), "Could not resume scanning while recording");
        const auto ppm = controller.devicePpm(); controller.setDevicePpm(ppm + 3.0);
        require(near(controller.devicePpm(), ppm + 3.0) && controller.recordingIq(), "PPM edit interrupted recording");
        controller.toggleIqRecording();
        controller.setScanning(true);
        require(controller.scanning(), "Scan did not restart after recording stopped");
        controller.stop();
        require(!controller.scanning(), "Stopping reception left the scanner active");
        return controllerState(controller);
    });

    report.run("edited bookmark group, tuning offset and flags survive a profile reopen", [&] {
        const QString profile = createProfile(profiles.path(), "edited-bookmark");
        QVariantList expected;
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            c.addBookmark("Original memory");
            require(c.saveBookmark(0, "Local repeater", "VHF", "145.600 MHz", "-12500", "NFM", "12500", false, true),
                    "Cannot edit the existing bookmark");
            expected = c.bookmarks();
            const auto entry = expected.first().toMap();
            require(expected.size() == 1 && entry.value("group").toString() == "VHF"
                        && near(entry.value("offsetHz").toDouble(), -12500.0) && !entry.value("favorite").toBool()
                        && entry.value("showOnSpectrum").toBool(), "Bookmark edit did not set the group, offset and flags");
            c.saveNow();
        }
        AppController restored(profile, logsFor(profile), nullptr, false);
        require(restored.bookmarks() == expected, "The profile lost edited bookmark fields");
        restored.recallBookmark(0);
        require(near(restored.tunedFrequency(), 145587500.0), "Bookmark recall ignored its additive offset");
        return QJsonObject{{"tuned_hz", restored.tunedFrequency()}};
    });
    report.run("frequency-range scanning validates steps wraps and rejects unavailable ranges", [&] {
        const QString profile = createProfile(profiles.path(), "range-scanning");
        AppController controller(profile, logsFor(profile), nullptr, false);
        controller.setFreeTuning(false);
        controller.setScanMode(1);
        require(controller.frequencyPreview("1e3", true) == "1000 Hz"
                && controller.frequencyPreview("95,5 MHz", false).isEmpty(), "Scan and tuning previews disagree");
        for (const auto* step : {"1000","1e3","1 kHz"}) {
            require(controller.configureScanRange("99.950 MHz","100.05 MHz",step)
                    && near(controller.scanStepHz(), 1000), "Default step units are not Hz");
        }
        const double before = controller.tunedFrequency();
        require(!controller.applyTunedFrequency("95,5 MHz") && near(controller.tunedFrequency(), before)
                && !controller.configureScanRange("100 MHz","100.02 MHz","1,5 kHz")
                && near(controller.scanStepHz(), 1000) && near(controller.scanStartHz(), 99950000),
                "Ambiguous decimal comma partially changed the receiver");
        require(controller.configureScanRange("99.950 MHz", "100.050 MHz", "25000"), "Valid scan range was rejected");
        require(!controller.configureScanRange("100.1 MHz", "100 MHz", "1 kHz"), "Reversed range was accepted");
        require(!controller.configureScanRange("99 MHz", "101 MHz", "1 kHz"), "Out-of-band offline range was accepted");
        require(!controller.configureScanRange("99.95 MHz", "100.05 MHz", "0 Hz"), "Zero scan step was accepted");
        controller.setScanning(true);
        require(controller.scanning() && near(controller.tunedFrequency(), 99950000.0), "Range did not start at its first point");
        for (double expected : {99975000.0, 100000000.0, 100025000.0, 100050000.0, 99950000.0}) {
            controller.skipScan();
            require(near(controller.tunedFrequency(), expected), "Range increment or wrap is incorrect");
        }
        controller.stop();
        require(!controller.audioRunning(), "Headless range scanner opened an audio device");
        return controllerState(controller);
    });

    report.run("scanner holds the tuned channel and records actual I/Q on a signal hit", [&] {
        const auto profile=createProfile(profiles.path(),"scan-capture");
        AppController c(profile,logsFor(profile),nullptr,false);
        require(c.setRecordingDirectory(QUrl::fromLocalFile(profiles.path())),"Cannot select capture directory");
        c.setScanMode(1); c.setScanRecordOnHit(true);
        require(c.configureScanRange("100 MHz","100 MHz","1000"),"Cannot tune demo scan range");
        c.setSquelchDb(-115);c.setScanning(true);
        require(pumpUntil([&]{return !c.scanning() && c.recordingIq();},4500),"Signal did not start IQ recording");
        const auto path=c.recordingStatus();
        require(pumpUntil([&]{return QFileInfo(path).size()>65536;}),"No live samples written after scan hit");
        c.toggleIqRecording();c.stop();
        WavIqSource source(std::filesystem::path(path.toStdWString()),false,false);
        require(source.isOpen() && near(source.info().centerFrequency,100e6),"Scan recording lost its frequency label");
        return QJsonObject{{"bytes",QFileInfo(path).size()}};
    });
    report.run("station instruments read and switch a local Shelly RPC peer", [&] {
        StationInstruments device;
        QTcpServer peer; require(peer.listen(QHostAddress::LocalHost),"Cannot bind station fixture");
        auto address=QStringLiteral("http://127.0.0.1:%1").arg(peer.serverPort());
        const auto exchange=[&](const QString& action,const QByteArray& path,const QByteArray& result) {
            device.outlet(address,2,action);
            require(pumpUntil([&]{return peer.hasPendingConnections();}),"Missing station RPC request");
            auto* socket=peer.nextPendingConnection();
            require(pumpUntil([&]{return socket->canReadLine();}) && socket->readLine().startsWith("GET "+path+" HTTP/"),"Wrong station RPC route");
            socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "+QByteArray::number(result.size())+"\r\n\r\n"+result);socket->disconnectFromHost();
            require(pumpUntil([&]{return !device.busy();}),"No station RPC result");
        };
        exchange("read","/rpc/Switch.GetStatus?id=2",R"({"output":false})");
        require(device.status().contains(QStringLiteral("关闭")),"Outlet state was not parsed");
        exchange("on","/rpc/Switch.Set?id=2&on=true",R"({"was_on":false})");
        require(device.status().contains(QStringLiteral("确认")),"Outlet command was not acknowledged");
        return QJsonObject{{"requests",2}};
    });
    report.run("bad WAV keeps the previous source", [&] {
        const QString profile = createProfile(profiles.path(), "bad-wav");
        AppController controller(profile, logsFor(profile));
        controller.setDemoIndex(6);
        const int originalSource = controller.sourceIndex();
        const QString originalName = controller.sourceName();
        const QString originalPath = controller.wavPath();
        int errors = 0;
        QObject::connect(&controller, &AppController::errorOccurred, &controller,
                         [&errors](const QString&) { ++errors; });
        const QString path = QDir(profile).filePath("broken.wav");
        writeBytes(path, "This is not a WAV file\n");
        controller.loadWavFile(QUrl::fromLocalFile(path));
        controller.loadWavFile(QUrl::fromLocalFile(QDir(profile).filePath("missing.wav")));
        controller.loadWavFile(QUrl("https://example.invalid/iq.wav"));
        require(errors == 3, "Rejected WAV loads did not report their failures");
        require(controller.sourceIndex() == originalSource && controller.sourceName() == originalName
                    && controller.wavPath() == originalPath, "Rejected WAV replaced the previous source");
        require(!controller.running() && !controller.audioRunning(), "Rejected WAV started reception or audio");
        return QJsonObject{{"reported_errors", errors}, {"state", controllerState(controller)}};
    });

    report.run("audio WAV rejection preserves stopped and running receivers", [&] {
        const QString profile = createProfile(profiles.path(), "audio-is-not-iq");
        const QString audioPath = QDir(profile).filePath("stereo-audio.wav");
        RecordingOptions options;
        options.writeMetadata = false;
        WavRecorder recorder;
#ifdef _WIN32
        const std::filesystem::path outputPath(audioPath.toStdWString());
#else
        const std::filesystem::path outputPath(audioPath.toStdString());
#endif
        require(recorder.start(outputPath, 48000, 2, std::numeric_limits<double>::quiet_NaN(), options),
                "Could not create the stereo audio recording");
        const std::vector<float> samples(48000, 0.125f);
        require(recorder.push(samples.data(), samples.size()), "Could not write stereo audio samples");
        recorder.stop();
        require(recorder.lastError().empty() && !QFileInfo::exists(audioPath + ".json"),
                "Audio fixture failed or unexpectedly relies on a JSON sidecar");

        // Old SDRX audio recordings have no RF center or embedded media type;
        // their own sidecar remains the only positive identification available.
        QByteArray legacyAudio = recordingFixture(2, 24000);
        const auto centerChunk = legacyAudio.indexOf("sdrx");
        require(centerChunk >= 0, "The legacy fixture has no center chunk to remove");
        legacyAudio.remove(centerChunk, 16);
        qToLittleEndian<quint32>(static_cast<quint32>(legacyAudio.size() - 8),
                                reinterpret_cast<uchar*>(legacyAudio.data() + 4));
        const QString legacyPath = QDir(profile).filePath("legacy-stereo-audio.wav");
        writeBytes(legacyPath, legacyAudio);
        writeBytes(legacyPath + ".json", R"({"sdrx_recording_version":1,"signal_type":"audio"})");

        AppController controller(profile, logsFor(profile), nullptr, false);
        controller.setDemoIndex(6);
        controller.setZoom(4.0);
        int errors = 0;
        QString lastError;
        QObject::connect(&controller, &AppController::errorOccurred, &controller,
                         [&](const QString& message) { ++errors; lastError = message; });
        for (const bool running : {false, true}) {
            if (running) controller.start();
            require(controller.running() == running, "Cannot prepare receiver state for audio rejection");
            const auto previousState = controllerState(controller);
            const auto previousSettings = controller.settings();
            const auto previousPath = controller.wavPath();
            for (const auto& path : {audioPath, legacyPath}) {
                const int previousErrors = errors;
                controller.loadWavFile(QUrl::fromLocalFile(path));
                require(errors == previousErrors + 1 && !lastError.isEmpty(), "Audio load was accepted or had no explanation");
                require(controllerState(controller) == previousState && controller.settings() == previousSettings
                            && controller.wavPath() == previousPath && controller.running() == running,
                        "Rejecting an audio WAV changed the current source, tuning, display or playback state");
            }
        }
        controller.stop();
        return QJsonObject{{"reported_errors", errors}, {"last_error", lastError}, {"audio_without_sidecar", audioPath}};
    });

    report.run("IQ playback keeps captured orientation and isolates file overrides from live settings", [&] {
        const QString profile = createProfile(profiles.path(), "iq-playback-processing");
        const QString path = QDir(profile).filePath("already-processed.wav");
        constexpr double rate = 48000.0, toneHz = -6000.0;
        using controller_detail::fsPath;
        RecordingOptions options;
        options.writeMetadata = false;
        options.iqProcessing = {true, true};
        WavRecorder writer;
        std::vector<cf32> waveform(48000);
        for (std::size_t i = 0; i < waveform.size(); ++i)
            waveform[i] = std::polar(0.25f, static_cast<float>(kTwoPi * toneHz * (i % 8) / rate));
        require(writer.start(fsPath(path), rate, 2, 7100000.0, options) && writer.push(waveform.data(), waveform.size()),
                "Could not create the already-processed IQ fixture");
        writer.stop();
        require(writer.lastError().empty() && !QFileInfo::exists(path + ".json"), "IQ fixture unexpectedly relies on a sidecar");

        AppController c(profile, logsFor(profile), nullptr, false);
        require(c.setRecordingDirectory(QUrl::fromLocalFile(profile)), "Cannot prepare controller recording directory");
        require(c.setSetting("source.iq_correction", true) && c.setSetting("source.invert_spectrum", true),
                "Cannot enable live input processing");
        c.loadWavFile(QUrl::fromLocalFile(path));
        const QString recorded = c.playbackIqStatus();
        require(c.sourceIndex() == 1 && recorded.contains("IQ 校正开") && recorded.contains("频谱反转开")
                    && !c.settings().value("source.iq_correction").toBool() && !c.settings().value("source.invert_spectrum").toBool(),
                "Processed WAV did not show its provenance, or it inherited live input controls");
        const auto captureTone = [&] {
            c.toggleIqRecording();
            require(c.recordingIq(), "Could not capture the played IQ samples");
            const QString saved = c.recordingStatus();
            pumpFor(180);
            c.toggleIqRecording();
            require(!c.recordingIq(), "IQ capture did not close");
            WavIqSource output(fsPath(saved), false, false);
            std::vector<cf32> samples(1024);
            require(output.isOpen() && output.read(samples.data(), samples.size()) == static_cast<std::ptrdiff_t>(samples.size()),
                    "Recorded playback has too few valid IQ samples");
            std::complex<double> phaseAdvance{};
            for (std::size_t i = 1; i < samples.size(); ++i)
                phaseAdvance += std::complex<double>(std::conj(samples[i - 1]) * samples[i]);
            return std::arg(phaseAdvance) * rate / kTwoPi;
        };
        const double unmodifiedTone = captureTone();
        require(near(unmodifiedTone, toneHz, 0.1), "Replay inverted processed IQ again");
        require(c.setSetting("source.invert_spectrum", true) && c.playbackIqStatus() == recorded,
                "A manual file override failed or modified the recording provenance");
        const double overriddenTone = captureTone();
        require(near(overriddenTone, -toneHz, 0.1), "Manual file override did not change replay orientation");
        c.saveNow();
        const auto saved = AppConfig::load(fsPath(c.configPath()), nullptr);
        require(saved.source.iq_correction && saved.source.invert_spectrum, "Playback leaked overrides into saved live settings");

        c.loadWavFile(QUrl::fromLocalFile(path));
        require(!c.settings().value("source.invert_spectrum").toBool(), "Opening a file reused a prior playback override");
        const QString legacyPath = QDir(profile).filePath("legacy.wav");
        writeBytes(legacyPath, recordingFixture(2, 24000));
        c.loadWavFile(QUrl::fromLocalFile(legacyPath));
        require(c.sourceIndex() == 1 && c.playbackIqStatus().contains("未知"), "Legacy IQ processing was reported as known");
        c.setSourceIndex(0);
        require(c.playbackIqStatus().isEmpty() && c.settings().value("source.iq_correction").toBool()
                    && c.settings().value("source.invert_spectrum").toBool(), "Returning to live mode lost the live preferences");
        c.stop();
        return QJsonObject{{"recorded_state", recorded}, {"default_tone_hz", unmodifiedTone}, {"manual_invert_tone_hz", overriddenTone}};
    });

    report.run("IQ playback can finish once, restart and change loop mode live", [&] {
        const QString profile = createProfile(profiles.path(), "play-once");
        AppController c(profile, logsFor(profile), nullptr, false);
        const auto wav = QUrl::fromLocalFile(QDir(profile).filePath("loop.wav"));
        writeBytes(wav.toLocalFile(), recordingFixture(2, 12000));
        c.loadWavFile(wav);
        c.start();
        require(c.running() && c.setSetting("source.file_loop", false), "Cannot switch to play-once while running");
        require(pumpUntil([&] { return !c.running(); }) && near(c.playbackPosition(), c.playbackDuration(), 1e-5), "One-shot WAV did not drain and stop at EOF");
        c.start();
        require(c.running() && pumpUntil([&] { return c.playbackPosition() > 0 && c.playbackPosition() < 0.24; }), "Playing again did not restart the file");
        c.stop();
        const auto raw = QUrl::fromLocalFile(QDir(profile).filePath("loop.iq"));
        writeBytes(raw.toLocalFile(), QByteArray(48000, 0));
        require(c.loadRawFile(raw, 48000, 100e6, "ci16_le"), "Cannot open RAW for play-once");
        c.start();
        require(pumpUntil([&] { return !c.running(); }) && near(c.playbackPosition(), 0.25, 1e-5), "RAW lost file loop preference");
        require(c.setSetting("source.file_loop", true), "Cannot restore loop playback");
        return controllerState(c);
    });

    report.run("RAW and SigMF imports retain their rates metadata and prior source on rejection", [&] {
        const QString profile = createProfile(profiles.path(), "raw-sigmf-import");
        AppController controller(profile, logsFor(profile), nullptr, false);
        const QByteArray iq = QByteArray::fromHex("001000f0").repeated(24000);
        const QString rawPath = QDir(profile).filePath("capture.raw");
        writeBytes(rawPath, iq);
        require(controller.loadRawFileText(QUrl::fromLocalFile(rawPath), "240 kSa/s", "433.920 MHz", "ci16_le"),
                "Valid RAW import parameters were rejected");
        require(controller.sourceIndex() == 1 && near(controller.sampleRate(), 240000.0)
                    && near(controller.centerFrequency(), 433920000.0) && !controller.freeTuning(),
                "RAW import lost its supplied rate, center or fixed-data tuning policy");
        require(near(controller.playbackDuration(), .1, 1e-6), "RAW duration does not match complete interleaved samples");
        const QString goodSource = controller.sourceName();
        controller.setDemoIndex(6);
        controller.setCenterFrequency(88500000.0);
        controller.setSourceIndex(1);
        require(controller.sourceIndex() == 1 && controller.wavPath() == rawPath && controller.sourceName() == goodSource
                    && near(controller.centerFrequency(), 433920000.0)
                    && near(controller.sampleRate(), 240000.0) && near(controller.playbackDuration(), .1, 1e-6),
                "Returning from a retuned demo lost RAW format, sample rate or file center frequency");
        const QString badRaw = QDir(profile).filePath("partial.raw");
        writeBytes(badRaw, QByteArray::fromHex("001000"));
        require(!controller.loadRawFile(QUrl::fromLocalFile(badRaw), 240000.0, 433920000.0, "ci16_le"),
                "Partial I/Q frame was accepted");
        require(!controller.loadRawFile(QUrl::fromLocalFile(rawPath), 0.0, 433920000.0, "ci16_le"),
                "RAW import accepted a zero sample rate");
        require(!controller.loadRawFile(QUrl::fromLocalFile(rawPath), 240000.0, 433920000.0, "unsupported"),
                "RAW import accepted an unsupported encoding");
        require(controller.wavPath() == rawPath && controller.sourceName() == goodSource,
                "Rejected RAW parameters replaced the previous source");
        const QString dataPath = QDir(profile).filePath("capture.sigmf-data");
        const QString metaPath = QDir(profile).filePath("capture.sigmf-meta");
        writeBytes(dataPath, iq);
        writeBytes(metaPath,
            R"({"global":{"core:version":"1.2.6","core:datatype":"ci16_le","core:sample_rate":240000},"captures":[{"core:sample_start":0,"core:frequency":145500000}],"annotations":[]})");
        require(controller.loadSigMfFile(QUrl::fromLocalFile(dataPath)), "SigMF data selection did not locate the matching metadata");
        require(controller.wavPath() == metaPath && near(controller.centerFrequency(), 145500000.0)
                    && near(controller.sampleRate(), 240000.0) && near(controller.playbackDuration(), .1, 1e-6),
                "SigMF import lost its capture metadata or sample count");
        require(controller.sourceWarning().isEmpty(), "A recorded center was labeled as manual");
        const QString manual = QDir(profile).filePath("manual.sigmf-meta");
        writeBytes(manual, R"({"global":{"core:version":"1.2.6","core:datatype":"ci16_le","core:sample_rate":240000,"core:dataset":"capture.sigmf-data"},"captures":[{"core:sample_start":0}]})");
        require(controller.loadSigMfFile(QUrl::fromLocalFile(manual))
                && controller.sourceWarning().contains("145.500000"), "Manual center warning disappeared on engine creation");
        controller.setCenterFrequency(99500000.);
        require(controller.sourceWarning().contains("99.500000"), "Manual center warning has a stale frequency");
        controller.setSourceIndex(0);
        require(controller.sourceWarning().isEmpty(), "Demo inherited a file warning");
        controller.setSourceIndex(1);
        require(controller.sourceWarning().contains("99.500000"), "Reopened file lost its manual center");
        require(controller.loadSigMfFile(QUrl::fromLocalFile(metaPath)) && controller.sourceWarning().isEmpty(),
                "A tagged SigMF retained the previous source warning");
        const QString sigmfSource = controller.sourceName();
        controller.setDemoIndex(6);
        controller.setCenterFrequency(88500000.0);
        controller.setSourceIndex(1);
        require(controller.sourceIndex() == 1 && controller.wavPath() == metaPath && controller.sourceName() == sigmfSource
                    && near(controller.centerFrequency(), 145500000.0) && near(controller.playbackDuration(), .1, 1e-6),
                "Returning from the demo lost SigMF metadata or reinterpreted its file type");
        const QString badMeta = QDir(profile).filePath("invalid.sigmf-meta");
        writeBytes(badMeta,
            R"({"global":{"core:version":"1.2.6","core:datatype":"unsupported","core:sample_rate":240000,"core:dataset":"capture.sigmf-data"},"captures":[{"core:sample_start":0,"core:frequency":145500000}]})");
        require(!controller.loadSigMfFile(QUrl::fromLocalFile(badMeta)), "Unsupported SigMF encoding was accepted");
        require(controller.sourceWarning().isEmpty() && controller.wavPath() == metaPath && near(controller.centerFrequency(), 145500000.0),
                "Rejected SigMF import changed the existing source");
        const QString badFrequencyMeta = QDir(profile).filePath("invalid-frequency.sigmf-meta");
        for (double frequency : {0.0, 20000000000.0}) {
            const QJsonObject document{
                {"global", QJsonObject{{"core:version", "1.2.6"}, {"core:datatype", "ci16_le"}, {"core:sample_rate", 240000}, {"core:dataset", "capture.sigmf-data"}}},
                {"captures", QJsonArray{QJsonObject{{"core:sample_start", 0}, {"core:frequency", frequency}}}}
            };
            writeBytes(badFrequencyMeta, QJsonDocument(document).toJson());
            require(!controller.loadSigMfFile(QUrl::fromLocalFile(badFrequencyMeta))
                        && controller.wavPath() == metaPath && near(controller.centerFrequency(), 145500000.0),
                    "Out-of-range SigMF center frequency was accepted or replaced the existing source");
        }
        return controllerState(controller);
    });

    report.run("RAW and SigMF file type and center survive saving while a retuned demo is selected", [&] {
        QJsonArray restoredSources;
        for (const bool sigmf : {false, true}) {
            const QString profile = createProfile(profiles.path(), sigmf ? "sigmf-saved-from-demo" : "raw-saved-from-demo");
            const QString dataPath = QDir(profile).filePath(sigmf ? "capture.sigmf-data" : "capture.raw");
            const QString filePath = sigmf ? QDir(profile).filePath("capture.sigmf-meta") : dataPath;
            writeBytes(dataPath, QByteArray::fromHex("001000f0").repeated(24000));
            if (sigmf) writeBytes(filePath,
                R"({"global":{"core:version":"1.2.6","core:datatype":"ci16_le","core:sample_rate":240000},"captures":[{"core:sample_start":0,"core:frequency":433920000}]})");
            QString sourceName;
            {
                AppController controller(profile, logsFor(profile), nullptr, false);
                QString loadError;
                QObject::connect(&controller, &AppController::errorOccurred, &controller,
                    [&loadError](const QString& message) { loadError=message; });
                const bool loaded = sigmf ? controller.loadSigMfFile(QUrl::fromLocalFile(filePath))
                    : controller.loadRawFile(QUrl::fromLocalFile(filePath), 240000.0, 433920000.0, "ci16_le");
                require(loaded, QStringLiteral("Could not load %1 for file-type persistence verification: %2")
                    .arg(sigmf ? "SigMF" : "RAW", loadError));
                sourceName = controller.sourceName();
                controller.setDemoIndex(6);
                controller.setCenterFrequency(88500000.0);
                controller.saveNow();
            }
            AppController restored(profile, logsFor(profile), nullptr, false);
            require(restored.sourceIndex() == 0 && near(restored.centerFrequency(), 88500000.0),
                    "Saved demo selection or its independent center did not survive reopening");
            restored.setSourceIndex(1);
            require(restored.sourceIndex() == 1 && restored.wavPath() == filePath && restored.sourceName() == sourceName
                        && near(restored.centerFrequency(), 433920000.0) && near(restored.sampleRate(), 240000.0)
                        && near(restored.playbackDuration(), .1, 1e-6) && !restored.freeTuning(),
                    "Reopening a profile saved in demo mode lost the last file's format, center or sample rate");
            restoredSources.append(controllerState(restored));
        }
        return QJsonObject{{"restored_sources", restoredSources}};
    });

    report.run("Three timestamped SigMF stations recover a known source with staggered recording windows", [profile=createProfile(profiles.path(),"tdoa-geometry")] {
        AppController c(profile,profile,nullptr,false);
        constexpr double unit = 299792458. / 1e6, degrees = unit / 6371000. * 180 / kPi;
        const int start[]{17,0,9}, arrival[]{5,8,3}, offset[]{2,3,1};
        const int east[]{0,3,6}, north[]{0,12,4};
        std::vector<cf32> signal(17080);
        std::mt19937 random(987); std::uniform_real_distribution<float> amplitude(-.5f,.5f);
        for (auto& iq : signal) iq={amplitude(random),amplitude(random)};
        QVariantList stations;
        for (int i=0; i<3; ++i) {
            const auto base=QDir(profile).filePath(QString("station-%1").arg(i));
            QJsonObject capture{{"core:sample_start",0},{"core:frequency",100000000},
                {"sdrx:device_time_ns",QString::number(1700000000000000000LL+1000LL*(start[i]-offset[i]))},
                {"sdrx:block_sample_offset",offset[i]}};
            QJsonObject global{{"core:version","1.2.0"},{"core:datatype","cf32_le"},{"core:sample_rate",1000000}};
            writeBytes(base+".sigmf-meta",QJsonDocument(QJsonObject{{"global",global},{"captures",QJsonArray{capture}}}).toJson());
            const auto data=signal.data()+16+start[i]-arrival[i];
            writeBytes(base+".sigmf-data",QByteArray(reinterpret_cast<const char*>(data),17000*sizeof(cf32)));
            stations.append(QVariantMap{{"file",QUrl::fromLocalFile(base+".sigmf-meta")},{"lat",north[i]*degrees},{"lon",east[i]*degrees}});
        }
        auto result=c.analyzeTdoa(stations,true);
        require(!result.contains("error"),result.value("error").toString());
        const auto delays=result["delays"].toList(), fixes=result["fixes"].toList();
        require(delays.size()==2 && near(delays[0].toMap()["us"].toDouble(),3,.005) && near(delays[1].toMap()["us"].toDouble(),-2,.005),"Signed, epoch-corrected lags differ");
        require(result["curves"].toList().size()==2 && std::any_of(fixes.begin(),fixes.end(),[&](const QVariant& fix){
            return near(fix.toMap()["lat"].toDouble(),4*degrees,.01*degrees) && near(fix.toMap()["lon"].toDouble(),3*degrees,.01*degrees);
        }),"Expected source intersection within three metres per axis");
        require(c.analyzeTdoa(stations,false).contains("error"),"Unconfirmed common epoch accepted");
        return QJsonObject{{"delays",QJsonArray::fromVariantList(delays)},{"fixes",QJsonArray::fromVariantList(fixes)}};
    });
    report.run("A second VFO can analyze the first VFO and remove or restore that route", [&] {
        const auto profile=createProfile(profiles.path(),"probe-input");
        AppController c(profile,profile,nullptr,false); c.start();
        require(c.addVfo()==1,"Cannot create B"); c.setAnalysisInput(0);
        c.selectProbe(int(ProbeTap::ProcessedIf),false);
        require(pumpUntil([&]{return c.probeFrame().contains("frequency") && near(c.probeFrame()["frequency"].toDouble(),c.tunedFrequency());}),"Analyzer did not receive A's IF");
        c.saveNow(); std::string error; const auto saved=AppConfig::load(controller_detail::fsPath(c.configPath()),&error);
        require(saved.analysisInputs.contains(1) && saved.analysisInputs.at(1)==0,"Route missing from saved configuration");
        c.setActiveVfo(0); c.setAnalysisInput(1); require(c.removeVfo(1) && c.analysisInput()==0,"Removed source still selected");
        require(c.addVfo()==1 && c.analysisInput()==1,"Reused VFO inherited a stale input");
        require(c.editIfNotch(-1,450,100,20),"Create B notch");
        const auto bToken = c.ifOptions()["editToken"].toString();
        c.setActiveVfo(0);
        require(c.editIfNotch(-1,900,150,30) && !c.editIfNotch(0,1250,130,32,bToken)
                && !c.removeIfNotch(0,bToken),"Stale B selection changed A");
        const auto aToken = c.ifOptions()["editToken"].toString();
        require(c.removeIfNotch(0,aToken) && c.editIfNotch(-1,700,105,20)
                && !c.removeIfNotch(0,aToken),"Reused row accepted an old edit token");
        require(c.removeVfo(1) && c.addVfo()==1 && !c.editIfNotch(0,1100,200,60,bToken),"Reused B accepted a stale edit");
        return QJsonObject{{"from","A"},{"to","B"}};
    });
    report.run("Local trunk event stream filters grants, follows MPT analog voice and releases the VFO", [&] {
        auto profile=createProfile(profiles.path(),"trunk-events"); AppController c(profile,profile,nullptr,false);
        QTcpServer server; require(server.listen(QHostAddress::LocalHost),"SSE fixture cannot listen");
        c.start(); require(pumpUntil([&]{return c.receiveReady();}),"No demo input");
        for (const QString proto:{"tetra","mpt1327"}) {
            require(c.followExternalTrunk(proto,"lab",server.serverPort(),42),"Cannot start event follow");
            require(pumpUntil([&]{return server.hasPendingConnections();}),"No event connection");
            auto* peer=server.nextPendingConnection();
            require(pumpUntil([&]{return peer->canReadLine();}) && peer->readLine().startsWith("GET /api/v1/events "),"Unexpected SSE path");
            peer->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n: stream\n\n");
            QJsonObject grant{{"protocol",proto},{"system","lab"},{"group_id",42},{"frequency_hz",c.centerFrequency()+25000}};
            auto send=[&](QString kind,QJsonObject data){auto json=QJsonDocument(QJsonObject{{"kind",kind},{"payload",data}}).toJson(QJsonDocument::Compact); peer->write("data: "+json+"\n\n");};
            auto other=grant; other["group_id"]=13; send("grant",other); other=grant;other["encrypted"]=true;send("grant",other);
            require(pumpUntil([&]{return c.trunkStatus().contains(uiText("等待组呼授权"));}) && !c.trunkStatus().contains("TG"),"Unwanted grant accepted");
            send("grant",grant); require(pumpUntil([&]{return c.trunkStatus().contains("TG 42");}),"Valid grant not followed");
            if (proto=="mpt1327") require(c.trunkStatus().contains("VFO"),"No in-band MPT voice channel");
            send("call.end",{{"grant",grant}}); require(pumpUntil([&]{return !c.trunkStatus().contains("TG 42");}),"The call did not release");
            peer->disconnectFromHost(); require(pumpUntil([&]{return !c.followingP25();}),"SSE disconnect left a follower active");
        }
        return QJsonObject{{"protocols",QJsonArray{"tetra","mpt1327"}},{"source","local SSE fixture"}};
    });
    report.run("DSD-FME trunk rig retunes and releases its local frequency control", [&] {
        const auto profile=createProfile(profiles.path(),"trunk-rig"); AppController c(profile,profile,nullptr,false);
        c.start(); require(pumpUntil([&]{return c.receiveReady();}),"Demo unavailable");
        const double home=c.tunedFrequency(); QJsonArray systems;
        for (const QString system : {"P25","DMR","NXDN48","NXDN96"}) {
            if (!radio::StreamDecoder::available(radio::StreamMode::TrunkP25)) break;
            require(c.followTrunkSystem(system,0,{}),"Could not mount "+system);
            const auto channelAt = [&](double hz) {
                const auto rows = c.radioChannels();
                if (rows.size() != 1) return false;
                const auto row = rows.first().toMap();
                return row["key"] == "trunk" && !row["label"].toString().isEmpty()
                    && near(row["frequency"].toDouble(), hz);
            };
            require(pumpUntil([&]{return channelAt(home);}),"Missing trunk channel in the receiver list");
            const int port=c.trunkPort(); QTcpSocket peer; peer.connectToHost(QHostAddress::LocalHost,port);
            require(pumpUntil([&]{return peer.state()==QTcpSocket::ConnectedState;}),"Cannot connect to the trunk tuner");
            const auto target=qRound64(home+20000); peer.write("F "+QByteArray::number(target)+"\nf\n");
            QByteArray reply; require(pumpUntil([&]{reply+=peer.readAll();return reply.count('\n')==2;}),"Tuner timeout");
            require(reply=="RPRT 0\n"+QByteArray::number(target)+"\n" && near(c.tunedFrequency(),target),"Decoder retune failed");
            require(pumpUntil([&]{return channelAt(target);}),"Trunk channel still shows the old frequency");
            require(c.followP25(false,0) && near(c.tunedFrequency(),home),"Control frequency was not restored");
            require(pumpUntil([&]{return peer.state()==QTcpSocket::UnconnectedState;}) && !c.trunkPort(),"Rig socket still active");
            systems.append(system);
        }
        return QJsonObject{{"systems",systems}};
    });
#if SDRX_HAS_SOAPY
    report.run("bounded hardware center list retunes only between simulated transmit bursts", [&] {
        selftest::registration();
        radio::TxChannel c; c.mode=radio::TxMode::Carrier;
        radio::OutputSpec s; s.type=radio::Output::Hardware; s.endpoint="driver=sdrx_controller_test,profile=tx_ok";
        s.rate=48000; s.seconds=4; s.centers={100e6,110e6,90e6}; s.frequency=s.centers.front(); s.centerDwellMs=50;
        const auto activated=selftest::txActivated.load(),released=selftest::txReleased.load();
        std::atomic_bool cancel=false; radio::transmit(std::span(&c,1),s,cancel);
        require(selftest::txActivated==activated+3 && selftest::txReleased==released+3,"Expected one activation per frequency");
        return QJsonObject{{"segments",3}};
    });
    report.run("An independent P25 control capture sends an out-of-band grant to a second receiver", [&] {
        selftest::registration(); const auto profile=createProfile(profiles.path(),"p25-second");
        const auto path=QDir(profile).filePath("control.cf32");
        // OP25 p25craft (c96c9312), NAC 293, 100.300 MHz base + 20 x 1.25 kHz, TG 42.
        const auto packets=QByteArray::fromHex("5575f5ff77ff2937f921452aebb3078948a5e9bffe42c1222fcd5560ba48494244acbc89ac1329c00000000001"
                                              "5575f5ff77ff2937f921452aebb30488888992e725922cc2122231888b80a888a08888b92a2c15f00000000001");
        constexpr int rate=48000; double phase=0; std::vector<cf32> iq;
        for (int repeat=0;repeat<32;++repeat) for (unsigned char byte:packets) for (int shift=6;shift>=0;shift-=2) {
            constexpr int levels[]{600,1800,-600,-1800}; const int hz=levels[(byte>>shift)&3];
            for (int j=0;j<rate/4800;++j) { phase=std::remainder(phase+kTwoPi*hz/rate,kTwoPi); iq.push_back(std::polar(.6f,float(phase))); }
        }
        writeBytes(path,QByteArray(reinterpret_cast<const char*>(iq.data()),qsizetype(iq.size()*sizeof(cf32))));
        AppController c(profile,profile,nullptr,false);
        require(c.loadRawFile(QUrl::fromLocalFile(path),rate,100e6,"cf32_le"),"Cannot load P25 capture");
        c.setTunedFrequency(100e6); c.start(); require(pumpUntil([&]{return c.receiveReady();}),"No capture samples");
        const QString voiceDevice = "driver=sdrx_controller_test,profile=tx_duplex,serial=VOICE";
        if (!radio::rxAvailable(radio::RxKind::P25p1)) {
            require(!c.followP25(true,42,voiceDevice,240000) && !c.followingP25(),
                    "RX2 accepted a missing voice decoder");
            require(c.mountReceiver("p25cc",false,45.45,170,false,{}), "Cannot mount the built-in control decoder");
            require(pumpUntil([&]{
                const auto rows = c.radioChannels();
                return !rows.empty() && rows.first().toMap()["text"].toString().contains("TG 42 · 100325000 Hz");
            },4500), "No grant from the built-in control decoder");
            return QJsonObject{{"voice_decoder_available",false},{"rx2_rejected",true},{"granted_hz",100325000}};
        }
        require(c.followP25(true,42,voiceDevice,240000),"Cannot start RX2");
        require(pumpUntil([&]{return c.trunkStatus().contains("TG 42") && c.trunkStatus().contains("RX2");},4500),"External grant missing: "+c.trunkStatus());
        const auto status=c.trunkStatus(); require(c.tunedFrequency()==100e6 && c.centerFrequency()==100e6,"Control channel was retuned");
        require(c.followP25(false,0) && !c.followingP25(),"Second receiver was not released");
        return QJsonObject{{"status",status},{"control_hz",100000000},{"granted_hz",100325000}};
    });
    report.run("AFC tracks IF on both one-sided passband edges and ignores hidden RTTY fields", [&] {
        QJsonObject result;
        for (const int side : {1,-1}) {
            const QString mode=side==1 ? "USB" : "LSB";
            const auto profile=createProfile(profiles.path(),"afc"+mode);
            const auto path=QDir(profile).filePath("edge.cf32");
            constexpr int rate=240000;
            constexpr double center=100e6;
            const double dial=center-side*119500, target=dial+side*100;
            std::vector<cf32> cycle;
            for (int n=0;n<rate/10;++n) cycle.push_back(std::polar(.5f,float(std::remainder(kTwoPi*n*(-side*117900.)/rate,kTwoPi))));
            writeBytes(path,QByteArray(reinterpret_cast<const char*>(cycle.data()),qsizetype(cycle.size()*sizeof(cf32))).repeated(50));
            AppController c(profile,profile,nullptr,false);
            require(c.loadRawFile(QUrl::fromLocalFile(path),rate,center,"cf32_le"),"Cannot open AFC reference");
            c.selectMode(mode); c.setBandwidthHz(3000); c.setTunedOffset(dial-center);
            const auto invalid=std::numeric_limits<double>::quiet_NaN();
            require(!c.mountReceiver("rtty",false,invalid,0,true,{}),"Invalid RTTY parameters accepted");
            require(c.mountReceiver("afc",side<0,invalid,0,true,{}) && c.activeModeName()==mode && c.activeFrequency()==dial,
                    mode+" edge mount failed");
            c.start();
            const bool converged=pumpUntil([&]{return std::abs(c.activeFrequency()-target)<10;},4000);
            c.stop();
            require(converged,mode+" AFC failed at "+QString::number(c.activeFrequency(),'f',0));
            result[mode]=c.activeFrequency()-target;
        }
        return result;
    });
    report.run("Independent RX samples and bounded TX share one full-duplex Soapy device", [&] {
        selftest::registration(); const auto profile=createProfile(profiles.path(),"duplex");
        const QString args="driver=sdrx_controller_test,profile=tx_duplex";
        AppController c(profile,profile,nullptr,false);
        require(c.applyDeviceArguments(args),"Cannot select duplex test device"); c.setSourceIndex(2); c.start();
        require(pumpUntil([&]{return c.receiveReady() && selftest::duplexReads>1;}),"No RX samples");
        const auto rxHz=c.centerFrequency(),rxRate=c.sampleRate(); const int writes=selftest::simultaneousWrites.load();
        QVariantMap options{{"endpoint",args},{"frequency",101e6},{"rate",48000},{"seconds",4},{"gain",0}};
        require(c.addTxChannel("am",{}) && c.armPtt(true) && c.pressPtt(options),"Cannot arm duplex PTT");
        require(pumpUntil([&]{return selftest::simultaneousWrites>writes;}),c.txState()["status"].toString());
        const int reads=selftest::duplexReads.load();
        require(pumpUntil([&]{return selftest::duplexReads>reads+2 && c.txState()["ptt"]=="keyed";}),"RX stalled during TX");
        c.releasePtt(); require(pumpUntil([&]{return !c.txState()["busy"].toBool();}) && c.running() && c.centerFrequency()==rxHz && c.sampleRate()==rxRate,"TX release disturbed RX");
        return QJsonObject{{"rx_hz",rxHz},{"rx_rate",rxRate},{"tx_hz",101e6},{"tx_rate",48000},{"simultaneous_writes",selftest::simultaneousWrites.load()-writes}};
    });
    report.run("PTT release, cancellation during setup, unplug and deadline close a simulated Soapy TX stream", [&] {
        selftest::registration();
        const QString profile=createProfile(profiles.path(), "ptt");
        AppController c(profile,profile,nullptr,false);
        require(c.addTxChannel("am",{}),"Missing native TX channel");
        const auto opts=[](const char* target,int seconds) { return QVariantMap{{"endpoint",QStringLiteral("driver=sdrx_controller_test,profile=")+target},{"seconds",seconds},{"rate",48000},{"frequency",100e6},{"gain",0}}; };
        const auto idle=[&]{return c.txState()["ptt"]=="idle" && !c.txState()["busy"].toBool();};
        const auto press=[&](const char* target,int seconds) { require(c.armPtt(true) && c.pressPtt(opts(target,seconds)),"Cannot key simulated PTT"); };
        require(!c.pressPtt(opts("tx_ok",1)) && !c.runTransmitter("hardware",opts("tx_ok",1)),"Hardware keyed without arming");
        selftest::txOpened=0; selftest::txActivated=0; selftest::txReleased=0; selftest::txClosed=0; selftest::txWrites=0;
        const auto arm=[&]{require(c.armRemotePtt(opts("tx_ok",5)) && c.txState()["remoteArmed"].toBool(),"PTT grant missing");};
        const auto rejected=[&]{require(!c.triggerRemotePtt() && idle() && !c.txState()["remoteArmed"].toBool()
                             && selftest::txOpened==0 && selftest::txWrites==0,"Changed grant reached the mock device");};
        arm(); require(c.addTxChannel("rtty",{}),"Cannot edit channels"); rejected();
        arm(); c.removeTxChannel(1); rejected();
        arm(); ControllerTestAccess::expirePtt(c); rejected();
        arm(); require(!c.pressPtt(opts("tx_ok",1)),"Manual key bypassed remote grant");
        c.invalidatePtt(); rejected();
        const auto file=QDir(profile).filePath("input.wav");
        writeBytes(file,"first");
        require(c.addTxChannel("am",{{"input",QUrl::fromLocalFile(file)}}),"No input channel");
        arm(); writeBytes(file,"replaced"); rejected();
        arm(); require(QFile::rename(file,file+".old"),"Cannot replace the fixture");
        writeBytes(file,"replaced"); rejected(); c.removeTxChannel(1);
        arm(); c.setSourceIndex(1); rejected(); c.setSourceIndex(0);
        require(!c.triggerRemotePtt() && c.armRemotePtt(opts("tx_ok",5)) && c.triggerRemotePtt() && !c.triggerRemotePtt(),
                "Remote trigger did not consume exactly one local authorization");
        require(pumpUntil([&]{return c.txState()["ptt"]=="keyed" && selftest::txWrites>0;}),c.txState()["status"].toString());
        c.releasePtt(); require(pumpUntil(idle) && selftest::txReleased==1 && selftest::txClosed==1,"Release did not close stream");
        press("tx_slow",5); require(pumpUntil([]{return selftest::txOpened==2;}),"Slow setup missing");
        c.releasePtt(); require(pumpUntil(idle) && selftest::txActivated==1 && selftest::txClosed==2,"Keyed after release during setup");
        press("tx_disconnect",5); require(pumpUntil(idle) && selftest::txReleased==2 && selftest::txClosed==3 && c.txState()["status"].toString().contains("TX"),"Write failure did not unkey");
        press("tx_ok",1); require(pumpUntil(idle,2500) && selftest::txReleased==3 && selftest::txClosed==4 && c.txState()["status"].toString().contains("超时"),"Wall-clock timeout did not unkey");
        {
            AppController closing(profile,profile,nullptr,false);
            require(closing.addTxChannel("am",{}) && closing.armPtt(true) && closing.pressPtt(opts("tx_ok",5)),"Cannot test exit");
            require(pumpUntil([&]{return closing.txState()["ptt"]=="keyed";}),"Exit test not keyed");
        }
        require(selftest::txReleased==4 && selftest::txClosed==5,"Exit left the hardware stream active");
        return QJsonObject{{"activated",int(selftest::txActivated)},{"deactivated",int(selftest::txReleased)},{"closed",int(selftest::txClosed)}};
    });
#endif
    report.run("Stable VFO IDs, independent squelch and IF persist across a live channel removal", [&] {
        const QString profile = createProfile(profiles.path(), "multi-vfo");
        {
            AppController c(profile, profile, nullptr, false);
            c.setRecordingDirectory(QUrl::fromLocalFile(profile));
            c.start();
            require(c.addVfo() == 1 && c.addVfo() == 2, "Missing VFO C");
            const double cHz = c.centerFrequency() - 31000;
            require(c.tuneActive(cHz) && c.setSetting("audio.snr_squelch", true)
                && c.setSetting("audio.snr_threshold_db", 18) && c.editIfNotch(-1, 300, 50, 30), "Edit C");
            require(c.addVfo() == 3 && c.tuneActive(cHz+12000), "Missing VFO D");
            require(!c.settings()["audio.snr_squelch"].toBool(), "C settings leaked to D");
            c.setActiveVfo(2);
            require(near(c.activeFrequency(), cHz) && c.settings()["audio.snr_squelch"].toBool(), "C tuning/gate lost");
            require(c.setSetting("recording.audio_route", "C") && c.setSetting("recording.on_squelch", true), "C recording settings");
            c.toggleAudioRecording(); require(c.recordingAudio(), "C did not arm");
            require(c.removeVfo(2) && !c.recordingAudio() && c.activeVfo() == 0 && c.running(), "Live removal");
            c.setActiveVfo(3); require(near(c.activeFrequency(), cHz+12000), "D renumbered");
            require(c.setSetting("vfo.pan", .75) && c.setSetting("audio.snr_squelch", true), "Edit D");
            c.stop(); c.saveNow();
        }
        AppController restored(profile, profile, nullptr, false); restored.setActiveVfo(3);
        require(restored.activeVfo() == 3 && restored.settings()["audio.snr_squelch"].toBool()
            && near(restored.vfos()[3].toMap()["pan"].toDouble(), .75, 1e-6), "D did not survive reload");
        require(restored.addVfo() == 2 && !restored.settings()["audio.snr_squelch"].toBool(), "C slot not cleanly reused");
        return QJsonObject{};
    });
    report.run("Rigctld TCP stream framing, Doppler updates, initial pull and bidirectional frequency sync", [&] {
        AppController c(createProfile(profiles.path(), "rig-control"), profiles.path(), nullptr, false);
        QTcpServer reserve; require(reserve.listen(QHostAddress::LocalHost), "Allocate port");
        const auto port = reserve.serverPort(); reserve.close();
        require(c.startRigControl(false, {}, port), "Listen");
        QTcpSocket peer; peer.connectToHost(QHostAddress::LocalHost, port);
        require(pumpUntil([&] { return peer.state()==QTcpSocket::ConnectedState; }), "Connect client");
        const auto target = qRound64(c.centerFrequency()+12000);
        peer.write("F "); peer.flush(); QCoreApplication::processEvents();
        peer.write(QByteArray::number(target) + "\nf\nM USB 2400\nm\nT 1\n");
        QByteArray replies;
        require(pumpUntil([&] { replies += peer.readAll(); return replies.endsWith("RPRT -11\n"); }), "Replies timed out");
        require(replies == "RPRT 0\n" + QByteArray::number(target) + "\nRPRT 0\nUSB\n2400\nRPRT -11\n" && near(c.activeFrequency(), target), "Rig command or readback mismatch");
        c.stopRigControl();
        QTcpServer radio; require(radio.listen(QHostAddress::LocalHost), "Simulated radio");
        require(c.startRigControl(true, "127.0.0.1", radio.serverPort()), "Start client");
        require(pumpUntil([&] { return radio.hasPendingConnections(); }), "Connect to radio");
        auto* remote = radio.nextPendingConnection();
        auto nextCommand = [&] { require(pumpUntil([&] { return remote->canReadLine(); }), "Missing client request"); return remote->readLine().trimmed(); };
        require(nextCommand() == "f", "Client must pull first");
        remote->write(QByteArray::number(target+1000)+'\n');
        require(pumpUntil([&] { return near(c.activeFrequency(), target+1000); }), "Radio knob did not update SDRX");
        require(nextCommand() == "f", "Remote change echoed back");
        require(c.tuneActive(target+2000), "Local knob");
        remote->write(QByteArray::number(target+1000)+'\n'); // A late read must not overwrite a local edit.
        require(nextCommand() == "F " + QByteArray::number(target+2000), "Local change not pushed");
        remote->write("RPRT 0\n");
        require(near(c.activeFrequency(), target+2000), "Stale rig read won");
        c.stopRigControl(); return QJsonObject{};
    });
    report.run("secondary VFO initializes near the active band and reports normalized bandwidth", [&] {
        const QString profile = createProfile(profiles.path(), "secondary-vfo-settings");
        AppController controller(profile, logsFor(profile), nullptr, false);
        controller.setCenterFrequency(433920000.0);
        controller.setTunedOffset(25000.0);
        require(controller.setSetting("secondary.enabled", true), "Enabling VFO B retained an unusable old-band default frequency");
        require(controller.settings().value("secondary.enabled").toBool()
                    && near(controller.settings().value("secondary.frequency").toDouble(), controller.tunedFrequency()),
                "New VFO B did not initialize at VFO A within the current sample window");
        require(controller.setSetting("secondary.mode", "NFM") && controller.setSetting("secondary.bandwidth_hz", 1500.0)
                    && !controller.setSetting("secondary.bandwidth_hz", 1499.0)
                    && near(controller.settings().value("secondary.bandwidth_hz").toDouble(), 1500.0),
                "NFM VFO B did not report its effective minimum bandwidth");
        for (const QString& mode : {QStringLiteral("USB"), QStringLiteral("LSB")}) {
            require(controller.setSetting("secondary.mode", mode) && controller.setSetting("secondary.bandwidth_hz", 500.0)
                        && !controller.setSetting("secondary.bandwidth_hz", 499.0)
                        && near(controller.settings().value("secondary.bandwidth_hz").toDouble(), 500.0),
                    "SSB VFO B did not report its effective minimum bandwidth");
        }
        require(controller.setSetting("secondary.enabled", false), "Could not restore disabled VFO B");
        return QJsonObject::fromVariantMap(controller.settings());
    });

    report.run("settings notifications publish current values for delegated setters", [&] {
        const QString profile = createProfile(profiles.path(), "settings-notifications");
        AppController controller(profile, logsFor(profile), nullptr, false);
        int notifications = 0;
        QVariantMap observed;
        QObject::connect(&controller, &AppController::settingsChanged, &controller, [&] {
            ++notifications;
            observed = controller.settings();
        });
        const std::pair<const char*, QVariant> changes[] = {
            {"audio.deemphasis", false}, {"audio.deemphasis", true},
            {"audio.volume", 0.37}, {"audio.squelch_db", -82.0},
            {"audio.muted", true}, {"audio.agc_enabled", false}, {"audio.plugins_enabled", true},
            {"demod.mode", "CW"}, {"demod.bandwidth_hz", 700.0},
            {"display.zoom", 4.0}, {"display.peak_hold", true},
            {"source.demo_free_tuning", false}, {"source.sample_rate", 480000.0},
            {"audio.filter_custom", true}, {"audio.filter_highpass_hz", 230.0}, {"audio.filter_lowpass_hz", 4200.0}
        };
        for (const auto& [key, value] : changes) {
            const int before = notifications;
            require(controller.setSetting(QString::fromLatin1(key), value), QStringLiteral("Setting rejected: %1").arg(key));
            require(notifications > before && observed.value(QString::fromLatin1(key)) == value,
                    QStringLiteral("settingsChanged did not publish the updated value for %1").arg(key));
        }
        require(!controller.setSetting("audio.filter_highpass_hz", 4200) && !controller.setSetting("audio.filter_lowpass_hz", 200),
                "Audio filter accepted an inverted passband");
        const int before = notifications;
        controller.setDeemphasis(false);
        require(notifications > before && !observed.value("audio.deemphasis").toBool(),
                "Direct property changes did not notify consumers of app.settings");
        return QJsonObject{{"notifications", notifications}, {"observed_settings", QJsonObject::fromVariantMap(observed)}};
    });

    report.run("unsupported hardware options reject without changing the selected source", [&] {
        const QString profile = createProfile(profiles.path(), "unsupported-hardware-options");
        AppController controller(profile, logsFor(profile), nullptr, false);
        controller.setDemoIndex(6);
        const auto originalSettings = controller.settings();
        const auto originalState = controllerState(controller);
        int errors = 0;
        QObject::connect(&controller, &AppController::errorOccurred, &controller,
                         [&](const QString&) { ++errors; });
        const std::pair<const char*, QVariant> changes[] = {
            {"source.direct_sampling", 1}, {"source.rtl_agc", true},
            {"source.offset_tuning", true}, {"source.bias_tee", true}
        };
        for (const auto& [key, value] : changes) {
            const int before = errors;
            require(!controller.setSetting(QString::fromLatin1(key), value), QStringLiteral("Unsupported option accepted: %1").arg(key));
            require(errors == before + 1 && controller.settings() == originalSettings
                        && controllerState(controller) == originalState,
                    "Rejected hardware option changed state or omitted its explanation");
        }
        return QJsonObject{{"reported_errors", errors}, {"source_index", controller.sourceIndex()}};
    });

    report.run("installed interface fonts reload and unavailable families fall back to automatic", [&] {
        const QString profile = createProfile(profiles.path(), "font-preferences");
        Theme theme;
        const QString automatic = theme.fontSans();
        const auto families = theme.fontFamilies();
        // The Windows offscreen plugin may expose zero fonts. Still test Auto,
        // invalid input and the missing-family fallback; native smoke tests
        // exercise selecting and autosaving a real installed font.
        const auto different = std::find_if(families.begin(), families.end(), [&](const QString& family) { return family != automatic; });
        const QString chosen = families.isEmpty() ? QString{} : different == families.end() ? families.front() : *different;
        const QString missing = QStringLiteral("SDRX-test-font-does-not-exist-57854");
        {
            AppController c(profile, logsFor(profile), nullptr, false);
            require(c.uiFontFamily().isEmpty() && c.setSetting("display.font_family", chosen), "Installed interface font was rejected");
            require(!c.setSetting("display.font_family", missing) && c.uiFontFamily() == chosen, "Invalid font changed the active selection");
            c.saveNow();
        }
        {
            AppController restored(profile, logsFor(profile), nullptr, false);
            theme.setFontFamily(restored.uiFontFamily());
            require(restored.uiFontFamily() == chosen && theme.selectedFontFamily() == chosen
                        && theme.fontSans() == (chosen.isEmpty() ? automatic : chosen),
                    "Chosen family did not restore from disk");
        }
        auto configPath = controller_detail::fsPath(QDir(profile).filePath("config.toml"));
        auto saved = AppConfig::load(configPath, nullptr);
        saved.display.font_family = missing.toStdString();
        require(saved.save(configPath, nullptr), "Cannot simulate a font that was uninstalled");
        AppController restored(profile, logsFor(profile), nullptr, false);
        theme.setFontFamily(restored.uiFontFamily());
        require(theme.fontSans() == automatic && theme.selectedFontFamily().isEmpty(), "Missing family did not fall back to automatic");
        return QJsonObject{{"available_families", families.size()}, {"automatic", automatic}, {"chosen", chosen}};
    });

    report.run("advanced settings validate values and persist actual controller state", [&] {
        const QString profile = createProfile(profiles.path(), "advanced-settings");
        const QVariantMap expected{
            {"display.ui_scale", 1.3}, {"display.show_band_plan", false}, {"display.color_trace", false},
            {"display.calibrated_power", true}, {"display.power_offset_db", -32.5},
            {"audio.wfm_stereo", false}, {"audio.rds_enabled", true}, {"audio.deemphasis_us", 50.0},
            {"audio.noise_blanker", true}, {"audio.noise_blanker_threshold", 9.0},
            {"audio.noise_reduction", true}, {"audio.noise_reduction_strength", 0.65},
            {"audio.notch_enabled", true}, {"audio.notch_hz", 1250.0}, {"audio.notch_width_hz", 140.0},
            {"recording.segment_mb", 128}, {"recording.write_metadata", false},
            {"source.demo_free_tuning", false}
        };
        {
            AppController controller(profile, logsFor(profile), nullptr, false);
            for (auto item = expected.cbegin(); item != expected.cend(); ++item) {
                require(controller.setSetting(item.key(), item.value()), QStringLiteral("Valid setting rejected: %1").arg(item.key()));
                require(controller.settings().value(item.key()) == item.value(), QStringLiteral("Setting was not applied: %1").arg(item.key()));
            }
            const QVariantMap before = controller.settings();
            struct BadSetting { const char* key; QVariant value; };
            const BadSetting invalidSettings[] = {
                {"display.ui_scale", .9}, {"display.ui_scale", 1.6}, {"display.color_trace", "bogus"},
                {"audio.noise_reduction_strength", 1.1}, {"audio.noise_reduction_strength", std::numeric_limits<double>::quiet_NaN()},
                {"audio.noise_blanker_threshold", 1.0}, {"audio.notch_hz", 20000.0},
                {"audio.notch_hz", "not a frequency"}, {"audio.notch_width_hz", 0.0},
                {"audio.deemphasis_us", 60.0}, {"recording.segment_mb", -1},
                {"recording.segment_mb", 1.5}, {"display.window", "not-a-window"},
                {"unknown.setting", 10}
            };
            int errors = 0;
            QObject::connect(&controller, &AppController::errorOccurred, &controller, [&errors](const QString&) { ++errors; });
            for (const auto& invalidSetting : invalidSettings) {
                const int previousErrors = errors;
                require(!controller.setSetting(QString::fromLatin1(invalidSetting.key), invalidSetting.value),
                        QStringLiteral("Invalid setting accepted: %1").arg(QString::fromLatin1(invalidSetting.key)));
                require(errors == previousErrors + 1 && controller.settings() == before,
                        "Rejected setting changed controller state or failed to explain its rejection");
            }
            controller.saveNow();
        }
        AppController restored(profile, logsFor(profile), nullptr, false);
        for (auto item = expected.cbegin(); item != expected.cend(); ++item)
            require(restored.settings().value(item.key()) == item.value(), QStringLiteral("Setting did not persist: %1").arg(item.key()));
        require(!restored.freeTuning(), "Persisted fixed demonstration tuning was ignored");
        return QJsonObject{{"settings", QJsonObject::fromVariantMap(restored.settings())}};
    });

    const QByteArray protectedFiles[] = {
        "# Future configuration\nschema_version = 999\n[source]\ncenter_frequency = 42000000.0\nfuture_field = 'keep'\n",
        "# Broken configuration must survive\nschema_version = 2\n[source\ncenter_frequency = 42000000.0\n"
    };
    for (int index = 0; index < 2; ++index) {
        report.run(index == 0 ? "controller preserves future configuration" : "controller preserves malformed configuration", [&, index] {
            const QString profile = createProfile(profiles.path(), QStringLiteral("protected-%1").arg(index));
            const QString path = QDir(profile).filePath("config.toml");
            writeBytes(path, protectedFiles[index]);
            {
                AppController controller(profile, logsFor(profile));
                controller.setMuted(true);
                controller.setVolume(0.21);
                controller.selectMode("USB");
                controller.setZoom(8.0);
                controller.addBookmark("must not overwrite protected config");
                controller.setDemoIndex(4);
                controller.setDiagnosticsActive(true);
                require(!controller.configWarning().isEmpty() && controller.diagnosticsText().contains(controller.configWarning()),
                        "Configuration warning disappeared during an engine rebuild");
                controller.saveNow();
                require(readBytes(path) == protectedFiles[index], "saveNow overwrote the protected file");
            }
            require(readBytes(path) == protectedFiles[index], "Controller destructor overwrote the protected file");
            return QJsonObject{{"original_bytes", protectedFiles[index].size()}, {"preserved_after_destructor", true}};
        });
    }

#ifdef _WIN32
    report.run("Per-plugin inventory, pending scans and profile persistence", [&] {
        const auto dir=createProfile(profiles.path(),"plugin-catalog");
        const auto name=QStringLiteral("demo_agc.dll");
        auto row=[&](const AppController& c){
            for (const auto& v:c.pluginCatalog()) if (v.toMap()["file"]==name) return v.toMap();
            return QVariantMap{};
        };
        {
            AppController c(dir,logsFor(dir),nullptr,false);
            require(c.pluginCatalog().size()>=5 && row(c)["abi"].toInt()==1 && row(c)["enabled"].toBool(),
                    "Plugin ABI or bundled processors missing");
            require(!c.setPluginEnabled("../demo_agc.dll",false) && c.setPluginEnabled(name,false) &&
                    !c.setPluginEnabled(name,true),"Concurrent or unknown plugin request was accepted");
            require(pumpUntil([&]{return !c.pluginScanBusy();},7000) && !row(c)["enabled"].toBool(),
                    "Worker stayed active after disable");
            c.saveNow();
        }
        AppController c(dir,logsFor(dir),nullptr,false);
        require(!row(c)["enabled"].toBool() && c.setPluginEnabled(name,true),"Disabled DLL was reloaded");
        require(pumpUntil([&]{return !c.pluginScanBusy();},7000) && row(c)["abi"].toInt()==1,
                "Worker could not be re-enabled");
        const auto modes=c.demodModes();
        for (const auto& m:modes) if (m.startsWith("X-")) {
            c.selectMode(m);
            require(c.activeModeName()==m && !c.setPluginEnabled("envelope_demod.dll",false),
                    "Allowed removal of a mounted demodulator");
            break;
        }
        return QJsonObject{{"plugins",c.pluginCatalog().size()}};
    });
#endif
    report.run("shared settings limits and concurrent configuration writers", [&] {
        const auto profile=createProfile(profiles.path(),"concurrent-settings");
        {
            AppController first(profile,logsFor(profile),nullptr,false);
            AppController second(profile,logsFor(profile),nullptr,false);
            require(first.minimumBandwidthHz("X-AM",240000)==100 && first.minimumBandwidthHz("USB",240000)==500,
                    "UI bandwidth bounds differ from demodulator");
            auto rig=first.rigReceiver();
            for (const auto& mode:QList<QByteArray>{"NFM","USB","LSB","CW","RAW"}) {
                int floor=int(minimumBandwidth(mode.toStdString(),first.sampleRate()));
                require(rig.setMode(mode,floor) && near(first.bandwidthHz(),floor),"Valid rig minimum rejected");
                require(!rig.setMode(mode,floor-1) && near(first.bandwidthHz(),floor),"Invalid rig width changed the channel");
                require(first.setSetting("demod.bandwidth_hz",floor+100) &&
                        !first.setSetting("demod.bandwidth_hz",floor-1) && near(first.bandwidthHz(),floor+100),
                        "Invalid setting silently changed passband");
            }
            for (const auto value:{.15,.85}) {
                require(first.setSetting("display.split_fraction",value) && near(first.splitFraction(),value),
                        "Split limit rejected by settings");
                first.saveNow();
            }
            require(!first.setSetting("display.split_fraction",.851) && near(first.splitFraction(),.85),
                    "Invalid split changed a setting");
            second.setSplitFraction(.33); second.saveNow();
            require(!second.configWarning().isEmpty(),"Other window overwrote profile without warning");
        }
        AppController restored(profile,logsFor(profile),nullptr,false);
        require(near(restored.splitFraction(),.85) && near(restored.bandwidthHz(),200),"Destructor overwrote the winning profile");
        return QJsonObject{{"split",restored.splitFraction()}};
    });
    report.run("named workspace restores channel layout, scanner settings and operator shortcuts", [&] {
        const auto path = createProfile(profiles.path(), "workspace-120");
        {
            AppController c(path, path, nullptr, false);
            c.setScanMode(1); c.setScanHoldSeconds(17); c.setScanRecordOnHit(true);
            require(c.configureScanRange("100 MHz", "100.05 MHz", "25 kHz"), "range");
            require(c.configureScanOptions(60, 120, true, true, "100000000"), "options");
            require(c.addVfo() == 1 && c.setShortcut("up", "Alt+F9"), "VFO or shortcut");
            require(!c.setShortcut("down", "Alt+F9"), "duplicate shortcut accepted");
            require(c.setSetting("recording.iq_bits", 8) && c.saveWorkspace("短波", {{"map", true}}), "save");
            require(!c.saveWorkspace("短波", {}) && !c.saveWorkspace("../elsewhere", {}), "name collision");
            c.removeVfo(1); c.addBookmark("shared memory"); c.setScanMode(0); c.setSetting("recording.iq_bits", 16);
            require(c.restoreWorkspace("短波") && c.activeVfo() == 1 && c.bookmarks().size() == 1, "restore");
            require(c.settings()["recording.iq_bits"].toInt() == 8, "IQ bit depth");
            c.saveNow();
        }
        AppController c(path,path,nullptr,false);
        require(!c.scanning() && c.scanMode()==1 && c.scanHoldSeconds()==17 && c.scanRecordOnHit(), "restart");
        const auto s=c.scanOptions();
        require(s["dwellMs"].toInt()==60 && s["hangMs"].toInt()==120 && s["peakSkip"].toBool() && s["autoMode"].toBool(), "timing");
        c.setScanRecordOnHit(false); c.setScanning(true);
        require(c.scanning() && c.tunedFrequency()==100025000, "excluded first point");
        c.stop(); return QJsonObject{{"first_unblocked_hz",c.tunedFrequency()}};
    });
    report.run("controller settings persist between instances", [&] {
        const QString profile = createProfile(profiles.path(), "persistence");
        {
            AppController controller(profile, logsFor(profile));
            controller.setMuted(true);
            controller.setVolume(0.23);
            controller.selectMode("CW");
            controller.setBandwidthHz(400.0);
            controller.setZoom(8.0);
            controller.setPeakHold(true);
            controller.setFrequencyStep(12500.0);
            controller.addBookmark("持久化测试");
            controller.saveNow();
        }
        AppController restored(profile, logsFor(profile));
        require(restored.muted() && near(restored.volume(), 0.23, 1e-8), "Audio settings did not persist");
        require(restored.demodModes().value(restored.demodIndex()) == "CW" && near(restored.bandwidthHz(), 400.0),
                "Mode and bandwidth did not persist");
        require(near(restored.zoom(), 8.0) && restored.peakHold(), "Display settings did not persist");
        require(near(restored.frequencyStep(), 12500.0) && restored.bookmarks().size() == 1,
                "Step and bookmarks did not persist");
        return controllerState(restored);
    });

    try {
        writeBytes(QDir(outputDirectory).filePath("report.json"), QJsonDocument(report.json("controller-self-test")).toJson());
    } catch (...) {
        return 2;
    }
    return report.failed == 0 ? 0 : 2;
}

void scheduleUiSmoke(AppController* controller, QQuickWindow* window,
                     const QString& outputDirectory) {
    auto state = std::make_shared<UiSmokeState>();
    state->controller = controller;
    state->window = window;
    state->directory = outputDirectory;
    state->elapsed.start();
    if (window != nullptr) {
        QObject::connect(window, &QQuickWindow::frameSwapped, QCoreApplication::instance(), [state] {
            state->renderedFrames.fetch_add(1, std::memory_order_relaxed);
        }, Qt::DirectConnection);
    }
    if (controller != nullptr) {
        QObject::connect(controller, &AppController::statsChanged, QCoreApplication::instance(), [state] {
            if (!state->controller || state->sourceGeneration == 0) return;
            ++state->spectrumStatsSamples;
            const auto& c = *state->controller;
            if (c.running() && std::isfinite(c.fftFps()) && c.fftFps() > 0.0)
                ++state->positiveSpectrumStats;
        });
        QObject::connect(controller, &AppController::errorOccurred, QCoreApplication::instance(),
                         [state](const QString& error) {
            const bool expected = !state->expectedErrorContext.isEmpty();
            const qint64 elapsed = state->elapsed.elapsed();
            if (expected) state->lastExpectedErrorMs = elapsed;
            else ++state->unexpectedErrors;
            state->errors.append(QJsonObject{{"elapsed_ms", static_cast<double>(elapsed)},
                                             {"message", error}, {"expected", expected},
                                             {"context", state->expectedErrorContext}});
        });
    }
    const auto add = [&](int delay, const char* name, UiAction action) {
        state->steps.push_back({delay, QString::fromUtf8(name), std::move(action)});
    };

    if(QCoreApplication::arguments().contains("--verify-geo-controls")) {
        add(150,"check compact orbital controls and manual TLE catalog selection",[](UiSmokeState& s){
            auto* w=uiObject(s,"geoWorkspace");
            s.window->resize(1080,720);w->setProperty("visible",true);w->setProperty("page",1);
            auto* service=static_cast<GeoService*>(s.controller->geo());
            const auto path=QDir(s.directory).filePath("local.tle");
            writeBytes(path,"Vanguard 1\n1 00005U 58002B   00179.78495062  .00000023  00000-0  28098-4 0  4753\n2 00005  34.2682 348.7242 1859667 331.7664  19.3264 10.82419157413667");
            service->importCatalog(QUrl::fromLocalFile(path));
            require(service->catalog().size()==1 && service->catalog().first().toMap()["norad"].toInt()==5,"Cannot load local TLE");
            uiObject(s,"satelliteTle")->setProperty("text",service->catalog().first().toMap()["tle"]);
            return QJsonObject{};
        });
        add(150,"check both edges of satellite form and rotator settings",[](UiSmokeState& s){
            s.window->grabWindow().save(QDir(s.directory).filePath("satellite-form.png"));
            auto* column=qobject_cast<QQuickItem*>(uiObject(s,"satelliteControls"));
            for(auto id:{"importOrbit","saveStation","siteLongitude","satelliteTle","rotatorTargetChoice"}) {
                auto* button=qobject_cast<QQuickItem*>(uiObject(s,id));
                auto rect=button->mapRectToItem(column,button->boundingRect());
                require(rect.left()>=-1 && rect.right()<=column->width()+1,QString("%1 extends to %2 of %3").arg(id).arg(rect.right()).arg(column->width()));
            }
            require(s.unexpectedErrors==0,"Unexpected errors in satellite controls");
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }
    if(QCoreApplication::arguments().contains("--verify-geo-layout")) {
        add(150,"load local radio and maritime features on a compact main window",[](UiSmokeState& s){
            s.window->resize(1080,720);
            auto* g=static_cast<GeoService*>(s.controller->geo());
            const auto path=QDir(s.directory).filePath("sample.geojson");
            writeBytes(path,R"({"type":"FeatureCollection","features":[
                {"type":"Feature","geometry":{"type":"Point","coordinates":[121.5,31.2]},"properties":{"name":"TEST AM","hz":100010000,"mode":"AM"}},
                {"type":"Feature","geometry":{"type":"Point","coordinates":[122.3,31.5]},"properties":{"kind":"port","name":"TEST PORT"}},
                {"type":"Feature","geometry":{"type":"LineString","coordinates":[[122.3,31.5],[122.6,31.6]]},"properties":{"name":"TEST ROUTE"}}]})");
            auto layer=g->loadLayer(QUrl::fromLocalFile(path));
            require(layer.size()==3 && layer[1].toMap()["kind"]=="port" && layer[2].toMap()["trail"].toList().size()==2,"GeoJSON radio or maritime data missing");
            auto* w=uiObject(s,"geoWorkspace");
            invokeUi(uiObject(s,"featuresButton"),"clicked");
            w->setProperty("localObjects",layer);
            require(QMetaObject::invokeMethod(w,"selectMarker",Q_ARG(QVariant,layer.front())),"Cannot select transmitter");
            require(s.controller->activeModeName()=="AM" && std::abs(s.controller->activeFrequency()-100010000)<1,"Map did not tune AM preset");
            return QJsonObject{};
        });
        add(250,"check spectrum association, feature pages, and local station persistence",[](UiSmokeState& s){
            auto* w=uiObject(s,"geoWorkspace");
            // In a hidden native window the first grab also performs layout polish.
            const auto compact=s.window->grabWindow();
            compact.save(QDir(s.directory).filePath("geo-station.png"));
            auto* frame=qobject_cast<QQuickItem*>(uiObject(s,"earthSurface"));
            require(frame && frame->width()>300 && frame->height()>120,
                    QString("Compact map is %1 x %2").arg(frame?frame->width():0).arg(frame?frame->height():0));
            auto* map=uiObject(s,"stationMap");
            map->setProperty("selectedUid","");
            s.controller->setActiveFrequency(100025000);
            s.controller->setActiveFrequency(100010000);
            require(map->property("selectedUid")=="local/0","VFO did not select associated transmitter");
            for(int i:{3,4,1}) {
                w->setProperty("page",i);pumpFor(100);
                require(s.window->grabWindow().save(QDir(s.directory).filePath(QString("geo-page%1.png").arg(i))),"No page image");
            }
            auto* service=static_cast<GeoService*>(s.controller->geo());
            service->remember(31.2,121.5,{},100010000,"AM");
            require(service->station()["lon"].toDouble()==121.5 && !s.unexpectedErrors,"Station profile failed");
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }
    if(QCoreApplication::arguments().contains("--verify-geo-portable")) {
        add(100,"index a portable track with an isolated archive and move it with IQ",[](UiSmokeState& s){
            const auto base=QDir(s.directory).filePath("flight.wav");
            const qint64 t=1600000000000LL;
            WavRecorder recorder;
            RecordingOptions options;options.recordRfBlocks=true;
            require(recorder.start(std::filesystem::path(base.toStdWString()),48000,2,1090e6,options),"Cannot create IQ segment");
            RfBlockState state;state.captureUtcNs=t*1000000;state.centerHz=1090e6;
            std::vector<cf32> samples(48000);
            require(recorder.pushIq(samples.data(),samples.size(),state),"Missing sample block");
            recorder.stop();
            const auto segments=recorder.takeWindows();
            require(segments.size()==1 && segments.front().startMs==t && segments.front().endMs==t+1000,"Segment boundary incorrect");
            geo::Archive source(QDir(s.directory).filePath("foreign.sqlite"));
            QVariantList rows;
            for(int i=1;i<=4;++i) rows<<QVariantMap{{"id","ABCDEF"},{"uid","0/adsb/ABCDEF"},{"kind","adsb"},
                {"lat",12.3+i*.01},{"lon",34.5},{"altFt",30000+i*100},{"time",t+i*250},{"raw","not for sharing"}};
            require(source.append(rows) && source.saveTrack(base,t,t+1000).isEmpty(),"Cannot save portable track");
            auto dest=QDir(s.directory).filePath("new-name.wav");
            require(QFile::rename(base,dest) && QFile::rename(base+".geo.jsonl",dest+".geo.jsonl"),"Cannot relocate track");
            auto bytes=readBytes(dest+".geo.jsonl");
            require(bytes.count('\n')==3 && !bytes.contains("not for sharing"),"Segment leaked an endpoint or packet");
            uiObject(s,"geoWorkspace")->setProperty("visible",true);
            s.controller->loadWavFile(QUrl::fromLocalFile(dest));s.controller->stop();s.controller->seekPlayback(.66);
            return QJsonObject{};
        });
        add(700,"render portable airborne trail, then generate a timestamp-free APRS input",[](UiSmokeState& s){
            auto* service=static_cast<GeoService*>(s.controller->geo());
            auto data=service->history();
            require(data.size()==1 && data.front().toMap()["trail"].toList().size()==2 && data.front().toMap()["altFt"].toInt()==30200,"Incorrect imported aircraft trail");
            auto& c=*s.controller;
            require(c.addTxChannel("ax25",{{"source","GEO-7"},{"text","!4903.50N/07201.75W-Geo"}}) &&
                    c.runTransmitter("file",{{"rate",48000},{"seconds",3}}),"Cannot synthesize APRS file");
            return QJsonObject{};
        });
        add(0,"decode a position using the relative sample clock",[](UiSmokeState& s){
            auto& c=*s.controller;
            c.playTxFile();c.setActiveFrequency(c.centerFrequency());
            require(c.mountReceiver("ax25",false,45.45,170,false),"Cannot mount APRS");
            c.start();
            return QJsonObject{};
        });
        state->steps.back().readyTimeoutMs=4000;
        state->steps.back().ready=[](UiSmokeState& s){return !s.controller->txState()["busy"].toBool();};
        add(0,"correlate decoder, raw packet and map without a UTC anchor",[](UiSmokeState& s){
            auto* g=static_cast<GeoService*>(s.controller->geo());
            auto rows=g->query("GEO-7",0,0);
            require(!rows.isEmpty() && rows.front().toMap().contains("fileMs") && !rows.front().toMap()["raw"].toString().isEmpty(),"Relative clock or raw bytes missing");
            require(g->history().size()==1 && g->history().front().toMap()["id"]=="GEO-7","Relative sample time did not reconstruct APRS");
            auto* geo=uiObject(s,"geoWorkspace");
            geo->setProperty("page",2);pumpFor(100);
            s.window->grabWindow().save(QDir(s.directory).filePath("decoder-hub.png"));
            invokeUi(geo,"dockRequested");pumpFor(100);
            require(uiObject(s,"stationMap")->property("docked").toBool(),"Map was not reparented");
            require(!s.unexpectedErrors,"Unexpected receiver error");
            return QJsonObject::fromVariantMap(rows.front().toMap());
        });
        state->steps.back().readyTimeoutMs=6000;
        state->steps.back().ready=[](UiSmokeState& s){return !static_cast<GeoService*>(s.controller->geo())->query("GEO-7",0,0).isEmpty();};
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-mission-review")) {
        add(180,"prepare an English desktop and a single APRS burst",[](UiSmokeState& s){
            auto& c=*s.controller;
            if (c.running()) c.stop();
            require(c.setSetting("display.language","en"),"Missing English catalog");
            invokeUi(uiObject(s,"openMission"),"triggered");
            c.selectSource(3);
            auto* server=new QTcpServer(&c);
            s.rtlServer=server;
            require(server->listen(QHostAddress::LocalHost),"Loopback socket failed");
            QObject::connect(server,&QTcpServer::newConnection,server,[server,&c] {
                streamMissionFixture(server->nextPendingConnection(),false,false,&c);
            });
            require(c.configureRtlTcp("127.0.0.1",server->serverPort(),"250 kSa/s",0,0,true),"No loopback receiver");
            c.setCenterFrequency(144775000);
            require(c.setSetting("recording.segment_mb",1) && c.setSetting("recording.sigmf",true),"No segment configuration");
            auto* g=static_cast<GeoService*>(c.geo());
            require(g->plan({{"id","APRS   /   LAB-7"},{"hz",144800000}},0,4,"NFM","auto",false,15000),g->status());
            uiObject(s,"missionCenter")->setProperty("section",2);
            return QJsonObject{};
        });
        add(180,"keep verified snapshot evidence separate from silent streaming output",[](UiSmokeState& s){
            auto* g=static_cast<GeoService*>(s.controller->geo());
            const auto job=g->report(g->reports().first().toMap()["id"].toString());
            const auto id=job["id"].toString();
            const auto rows=g->missionEvents(id,50,0);
            const auto first=rows.value(0).toMap();
            require(job["mounted"]=="ax25" && job["analysis"].toMap()["decode"].toMap()["validated"].toBool() &&
                    job["decode"].toMap()["state"]=="no-frames" && !job["packets"].toInt() &&
                    job["snapshotPackets"].toInt()==1 && rows.size()==1 && first["phase"]=="snapshot" &&
                    first["id"]=="LAB-7","The single packet was lost or counted twice: "+job["report"].toString());
            require(!g->missionSnapshot(id,first["time"].toLongLong()).isEmpty() &&
                    g->missionSnapshot("unrelated",first["time"].toLongLong()).isEmpty(),"Wrong mission track filter");
            require(uiObject(s,"missionSegment")->property("count").toInt()>1 &&
                    uiObject(s,"missionEventLog")->property("visible").toBool(),"No segment or event selection");
            const auto html=readBytes(job["html"].toString());
            require(html.contains("Protocol-checked snapshot frames") && html.contains("no-frames") &&
                    html.contains("LAB-7"),"Report combined the two evidence sources");
            auto image=capture(s,"mission-review.png",s.window->width(),s.window->height(),false);
            invokeUi(uiObject(s,"missionEventLog"),"clicked");
            return image;
        });
        state->steps.back().readyTimeoutMs=11500;
        state->steps.back().ready=[](UiSmokeState& s) {
            return !static_cast<GeoService*>(s.controller->geo())->reports().isEmpty();
        };
        add(180,"plan another observation from the archived packet at compact size",[](UiSmokeState& s){
            auto* hub=uiObject(s,"missionHub");
            const auto rows=hub->property("rows").toList();
            require(rows.size()==1 && hub->property("filtered").toBool(),"Unfiltered decoder hub");
            hub->setProperty("selected",rows.first());
            invokeUi(uiObject(s,"eventPlan"),"clicked");
            resizeWindow(s,1080,720);pumpFor(240);
            auto* button=qobject_cast<QQuickItem*>(uiObject(s,"missionEnqueue"));
            require(button && button->isVisible() && button->mapToScene(QPointF(0,button->height())).y()<720 &&
                    uiObject(s,"missionHz")->property("text").toString()=="144800000" &&
                    uiObject(s,"missionCenter")->property("section").toInt()==1,"Incomplete compact plan");
            return capture(s,"mission-compact.png",1080,720,false);
        });
        add(100,"require explicit physical access and reset the permission on close",[](UiSmokeState& s){
            auto* center=uiObject(s,"missionCenter");
            center->setProperty("section",3);
            auto* access=uiObject(s,"missionMcpAccess");
            auto* toggle=uiObject(s,"missionMcpToggle");
            auto* consent=uiObject(s,"missionConsent");
            auto* server=static_cast<McpServer*>(s.controller->mcp());
            uiObject(s,"missionMcpName")->setProperty("text","review-"+QString::number(QCoreApplication::applicationPid()));
            access->setProperty("currentIndex",2);
            require(!toggle->property("enabled").toBool(),"Physical mode enabled without confirmation");
            consent->setProperty("checked",true);
            invokeUi(toggle,"clicked");
            require(server->listening() && server->access()==2,"Cannot enable permission");
            invokeUi(toggle,"clicked");
            require(!server->listening() && server->access()==0 && access->property("currentIndex").toInt()==0 &&
                    !consent->property("checked").toBool(),"Permission survived closing");
            pumpFor(150);
            return capture(s,"mission-access.png",1080,720,false);
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-mission-apt") ||
        QCoreApplication::arguments().contains("--verify-mission-packet") ||
        QCoreApplication::arguments().contains("--verify-mission-delayed")) {
        const bool image=QCoreApplication::arguments().contains("--verify-mission-apt");
        const bool delayed=QCoreApplication::arguments().contains("--verify-mission-delayed");
        add(120,delayed ? "reacquire delayed bursts and replay their individual SigMF segment" :
                image ? "auto-select APT and register both orbital image strips" :
                        "auto-select AX.25 and archive validated APRS telemetry",[image,delayed](UiSmokeState& s){
            return receiveMissionFixture(s.directory,image,delayed);
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-mission")) {
        add(160,"open mission center and start a receive-only survey",[](UiSmokeState& s){
            auto& c=*s.controller;
            if (c.running()) c.stop();
            c.setDemoIndex(6);c.setMuted(true);
            invokeUi(uiObject(s,"openMission"),"triggered");
            require(uiObject(s,"missionCenter")->property("visible").toBool(),"Mission Center is not reachable");
            invokeUi(uiObject(s,"missionDiscover"),"clicked");
            auto* g=static_cast<GeoService*>(c.geo());
            require(g->survey()["enabled"].toBool() && !g->survey()["capture"].toBool(),"Survey did not start");
            return QJsonObject{};
        });
        add(160,"inspect multiple detected signals and create a plan from an AM observation",[](UiSmokeState& s){
            auto* g=static_cast<GeoService*>(s.controller->geo());
            auto* center=uiObject(s,"missionCenter");
            int identified=0;
            for (const auto& v:g->discoveries()) {
                const auto row=v.toMap();
                if (row["analysis"].toMap()["modulation"]=="AM" && std::abs(row["hz"].toDouble()-99950000)<500) {
                    center->setProperty("pickedHz",row["hz"]);++identified;
                }
            }
            require(identified && !s.controller->recordingIq(),"No AM observation or unexpected recording");
            pumpFor(120);
            auto image=capture(s,"mission-center.png",s.window->width(),s.window->height(),false);
            invokeUi(uiObject(s,"missionDiscover"),"clicked");
            invokeUi(uiObject(s,"missionPlan"),"clicked");
            require(center->property("section").toInt()==1,"Plan did not inherit the detection");
            resizeWindow(s,1080,720);
            uiObject(s,"missionSeconds")->setProperty("text","3");
            uiObject(s,"missionStart")->setProperty("text",QDateTime::currentDateTimeUtc().addSecs(3).toString(Qt::ISODateWithMs));
            invokeUi(uiObject(s,"missionEnqueue"),"clicked");
            require(g->queue().size()==1,"No queued job: "+g->status()+" / "+center->property("error").toString());
            return image;
        });
        state->steps.back().readyTimeoutMs=11000;
        state->steps.back().ready=[](UiSmokeState& s){
            auto* g=static_cast<GeoService*>(s.controller->geo());
            return g->survey()["rounds"].toInt()>=2 && g->discoveries().size()>=3;
        };
        add(340,"inspect compact plan and queue",[](UiSmokeState& s){
            return capture(s,"mission-plan.png",1080,720,false);
        });
        add(100,"record a scheduled signal with the reserved receiver",[](UiSmokeState& s){
            auto* g=static_cast<GeoService*>(s.controller->geo());
            require(g->task()["state"]=="recording" && s.controller->recordingIq(),"No active mission: "+g->status());
            uiObject(s,"missionCenter")->setProperty("section",2);
            return QJsonObject{};
        });
        state->steps.back().readyTimeoutMs=5500;
        state->steps.back().ready=[](UiSmokeState& s){return s.controller->recordingIq();};
        add(100,"review archive and load the exact captured channel",[](UiSmokeState& s){
            auto* g=static_cast<GeoService*>(s.controller->geo());
            auto job=g->report(g->reports().value(0).toMap()["id"].toString());
            require(job["state"]=="completed" && job["analysis"].toMap()["modulation"]=="AM","Mission incomplete: "+g->status());
            pumpFor(130);
            auto image=capture(s,"mission-archive.png",1080,720,false);
            require(g->replay(job["id"].toString()) && s.controller->sourceIndex()==1,"IQ replay failed: "+g->status());
            require(std::abs(s.controller->activeFrequency()-job["hz"].toDouble())<1,"Replay tuned to wrong channel");
            uiObject(s,"missionCenter")->setProperty("section",3);
            return image;
        });
        state->steps.back().readyTimeoutMs=7500;
        state->steps.back().ready=[](UiSmokeState& s){
            auto* g=static_cast<GeoService*>(s.controller->geo());
            return !g->automated() && !g->reports().isEmpty();
        };
        add(320,"connect an independent read-only MCP client through the desktop bridge",[](UiSmokeState& s){
            auto* server=static_cast<McpServer*>(s.controller->mcp());
            const auto pipe="ui-"+QString::number(QCoreApplication::applicationPid());
            uiObject(s,"missionMcpName")->setProperty("text",pipe);
            invokeUi(uiObject(s,"missionMcpToggle"),"clicked");
            require(server->listening() && server->access()==0,"Local read-only bridge unavailable");
            const auto client=QJsonDocument::fromJson(uiObject(s,"missionMcpConfig")->property("text").toString().toUtf8())
                               .object()["mcpServers"].toObject()["sdrx"].toObject();
            require(client["args"].toArray().last()==pipe,"Client JSON does not match selected instance");
            QProcess bridge;
            bridge.start(client["command"].toString(),{"--mcp-connect",pipe});
            require(bridge.waitForStarted(4000),"Client did not launch");
            bridge.write(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"desktop","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/list"}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"sdrx_receive","arguments":{"enabled":false}}}
{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"sdrx_state"}}
)");
            bridge.closeWriteChannel();
            require(pumpUntil([&]{return bridge.state()==QProcess::NotRunning;},7000) && bridge.exitCode()==0,"Bridge did not finish");
            const auto replies=bridge.readAllStandardOutput().trimmed().split('\n');
            require(replies.size()==4 && replies[0].contains("2024-11-05") && !replies[1].contains("sdrx_receive") &&
                    replies[2].contains("-32602") && !replies[3].contains("structuredContent") && server->lastTool()=="sdrx_state",
                    "Bad permissions, framing or protocol negotiation");
            pumpFor(100);
            auto image=capture(s,"mission-mcp.png",1080,720,false);
            invokeUi(uiObject(s,"missionMcpToggle"),"clicked");
            require(!server->listening() && !s.unexpectedErrors,"Bridge still listening or unexpected receiver error");
            return image;
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-geo-session")) {
        add(180,"decode independent AIS static reports and APRS telemetry",[](UiSmokeState& s){
            radio::Bytes ais(20);
            auto write=[&](int first,int count,unsigned value) {
                for(int i=0;i<count;++i) if((value>>(count-i-1))&1) ais[(first+i)/8]|=1<<(7-(first+i)%8);
            };
            write(0,6,24);write(8,30,123456789);write(40,6,1);write(46,6,2);
            auto a=radio::readAis(ais);
            require(a && a->traffic.call=="AB" && !a->latitude,"Type 24A did not preserve ship name");
            ais.assign(21,0);write(0,6,24);write(8,30,123456789);write(38,2,1);write(40,8,70);
            auto b=radio::readAis(ais);
            require(b && b->traffic.shipType==70 && !b->latitude,"Type 24B did not preserve ship type");
            radio::Bytes frame(14,0x40);
            frame[0]='A'<<1;frame[7]='B'<<1;frame[6]=0x60;frame[13]=0x61;
            frame.push_back(3);frame.push_back(0xf0);
            const std::string payload="T#001,012,123,000,255,109,10010101";
            frame.insert(frame.end(),payload.begin(),payload.end());
            auto m=radio::readPacket(frame);
            require(m && m->raw==frame && m->telemetry && m->telemetry->analog[3]==255 && m->telemetry->digital=="10010101","Missing decoded telemetry");
            auto* g=static_cast<GeoService*>(s.controller->geo());
            auto link=g->link(0,179.5,0,-179.5,100e6,30,30,300,5,"0,400,0");
            require(link["km"].toDouble()>111 && link["km"].toDouble()<112 && link["clearance"].toDouble()<0 &&
                    link["muf"].toDouble()>5 && link["path"].toList().size()==97,"Path and terrain obstruction failed");
            return QJsonObject{};
        });
        add(0,"execute a short scheduled reception in an isolated demo profile",[](UiSmokeState& s){
            QTemporaryDir isolated;
            require(isolated.isValid(),"No temporary profile available");
            auto dir=isolated.path();
            const auto t=QDateTime::currentMSecsSinceEpoch();
            const auto tle=QString("OMM,TEST,2026-001A,%1,15.5,0.0005,51.64,55,100,0,0,U,12345,1,1,0.0001,0,0").arg(QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ss.zzz"));
            auto p=radio::satellitePosition(tle,0,0,100025000,QDateTime::currentDateTimeUtc(),false);
            require(p.contains("lat"),"No synthetic SGP4 position");
            AppConfig config;
            config.recording_directory=QDir(s.directory).absoluteFilePath("mission/output").toStdString();config.audio.muted=true;
            std::string err;
            config.save(std::filesystem::path(QDir(dir).filePath("config.toml").toStdWString()),&err);
            QSettings settings(QDir(dir).filePath("geo.ini"),QSettings::IniFormat);
            settings.setValue("jobs",QVariantList{QVariantMap{{"start",t},{"end",t+4800},{"mode","NFM"},{"source","demo"},
                {"lat",p["lat"]},{"lon",p["lon"]},{"hz",100025000},{"vfo",0},{"tle",tle},{"audio",true},{"name","TEST"}}});
            settings.sync();
            AppController test(dir,logsFor(dir),nullptr,false);
            auto* service=static_cast<GeoService*>(test.geo());
            require(pumpUntil([&]{return test.recordingIq() && test.recordingAudio() && test.passTracking()["active"].toBool();},3400),
                    "Pass did not acquire: "+service->status());
            require(pumpUntil([&]{return !service->automated();},6500),"LOS cleanup did not run");
            require(pumpUntil([&]{return !service->finalizing();},4000),"Mission reports still pending");
            require(!test.running() && !test.recordingIq() && !test.recordingAudio() && !test.passTracking()["active"].toBool(),"Owned receiver not released");
            QDir out(QString::fromStdString(config.recording_directory));
            require(service->reports().size()==1,"Missing reception report");
            const auto record=service->report(service->reports().first().toMap()["id"].toString());
            auto report=QJsonDocument::fromJson(readBytes(record["report"].toString())).object();
            require(report["start"].toInteger()==t,"Stale pass report");
            require(QFileInfo(report["iq"].toString()).size()>8192 && QFileInfo(report["audioFile"].toString()).size()>8192,"IQ/audio did not contain samples");
            require(report["state"]=="completed" && report["kind"]=="sat" && report["analysis"].toObject().contains("samples") &&
                    QFileInfo(report["track"].toString()).size()>80 && !report["decode"].toObject()["validated"].toBool(),
                    "Pass analysis, independent frame verdict or orbital track missing");
            return report;
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-geo")) {
        add(180,"open Geo Explorer and the offline SGP4 example",[](UiSmokeState& s){
            s.controller->start();
            invokeUi(uiObject(s,"featuresButton"),"clicked");
            auto* geo=uiObject(s,"geoWorkspace");
            require(geo->property("visible").toBool() && !uiObject(s,"settingsDialog")->property("visible").toBool(),"Workspace navigation failed");
            invokeUi(geo,"previewOrbit");
            return QJsonObject{};
        });
        add(420,"render globe with ground track and spectrum",[](UiSmokeState& s){
            auto* surface=qobject_cast<QQuickItem*>(uiObject(s,"earthSurface"));
            require(surface && surface->isVisible() && surface->height()>160,"Globe is not visible");
            auto image=capture(s,"geo-explorer.png",s.window->width(),s.window->height(),false);
            uiObject(s,"geoWorkspace")->setProperty("page",1);
            const auto epoch=QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ss.zzz");
            auto data=QString(R"({"OBJECT_NAME":"TEST","EPOCH":"%1","MEAN_MOTION":15.5,"ECCENTRICITY":0.0005,"INCLINATION":51.64,"RA_OF_ASC_NODE":55,"ARG_OF_PERICENTER":100,"MEAN_ANOMALY":0,"NORAD_CAT_ID":12345,"BSTAR":0.0001})").arg(epoch);
            auto rows=geo::elements(data.toUtf8());
            require(rows.size()==1,"OMM import failed");
            uiObject(s,"satelliteTle")->setProperty("text",rows.first().toMap()["tle"]);
            invokeUi(uiObject(s,"weekForecast"),"clicked");
            return image;
        });
        add(320,"check week forecast, conflicting jobs and IQ start",[](UiSmokeState& s){
            auto* service=static_cast<GeoService*>(s.controller->geo());
            auto passes=service->prediction()["passes"].toList();
            require(passes.size()>7,"Seven-day forecast incomplete");
            const auto last=passes.size()-1;
            require(service->schedule(int(last),"NFM","",false,false),"Task rejected");
            require(!service->schedule(int(last),"NFM","",false,false),"Overlap accepted");
            service->cancel(0);
            auto image=capture(s,"geo-passes.png",s.window->width(),s.window->height(),false);
            uiObject(s,"geoWorkspace")->setProperty("page",2);
            s.controller->toggleIqRecording();
            s.iqPath=s.controller->recordingStatus();
            return image;
        });
        state->steps.back().readyTimeoutMs=6000;
        state->steps.back().ready=[](UiSmokeState& s){return !static_cast<GeoService*>(s.controller->geo())->computing();};
        add(850,"add georeferenced sample during real demo IQ capture",[](UiSmokeState& s){
            require(s.controller->recordingIq(),"IQ did not start");
            auto* service=static_cast<GeoService*>(s.controller->geo());
            service->measure(34.1,118.2);
            auto data=service->query("sample",0,0);
            require(data.size()==1,"Missing measurement");
            for(const QString format:{"JSON","GeoJSON","CSV"}) {
                auto path=QDir(s.directory).filePath("events."+format.toLower());
                service->exportRows(QUrl::fromLocalFile(path),format,data);
                require(readBytes(path).contains("118.2"),"Missing exported longitude");
            }
            return QJsonObject{};
        });
        add(1050,"open locally recorded IQ and seek past measurement",[](UiSmokeState& s){
            auto image=capture(s,"geo-decoder.png",s.window->width(),s.window->height(),false);
            s.controller->toggleIqRecording();
            s.controller->loadWavFile(QUrl::fromLocalFile(s.iqPath));
            s.controller->stop();
            s.controller->seekPlayback(s.controller->playbackDuration()-.15);
            uiObject(s,"geoWorkspace")->setProperty("page",0);
            return image;
        });
        add(700,"reconstruct target from capture time",[](UiSmokeState& s){
            auto* service=static_cast<GeoService*>(s.controller->geo());
            require(service->replayUtc()>0 && service->history().size()==1,"IQ timeline did not recover the target");
            s.controller->seekPlayback(0);
            return QJsonObject{};
        });
        add(700,"rewind removes future positions",[](UiSmokeState& s){
            auto* service=static_cast<GeoService*>(s.controller->geo());
            require(service->replayUtc()>0 && service->history().isEmpty(),"Future event leaked after rewind");
            require(!s.unexpectedErrors,"Unexpected controller errors");
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-rtl-buffers")) {
        // Explicit hardware-only check. Never selected by the normal smoke suite.
        add(150, "RTL device panel and manual stream arguments", [](UiSmokeState& s) {
            auto& c = *s.controller;
            c.stop();
            activateCombo(s, "sourceSelector", choiceIndex("rtl_usb"));
            require(c.receiverCheck()["driver"] == "rtlsdr" && c.devicePanel()["isOpen"].toBool(),
                    "No local RTL-SDR receiver");
            require(c.applySampleRate("2048000"), "RTL hardware rate was rejected");
            const auto buffer = [&] { return c.devicePanel()["buffers"].toMap(); };
            const int initial = buffer()["mode"].toInt();
            if (c.receiverCheck()["tuner"] == "FC0013") require(initial == 1, "Missing FC0013 automatic default");
            activateCombo(s, "rxBufferMode", 0);
            const int original = c.receiverCheck()["rtlBufferReadbackBytes"].toInt();
            require(original > 0, "Driver MTU unavailable");
            activateCombo(s, "rxBufferMode", 2);
            activateCombo(s, "rxBufferSize", int(buffer()["sizes"].toList().indexOf(65536)));
            activateCombo(s, "rxBufferCount", int(buffer()["counts"].toList().indexOf(8)));
            const auto r = c.receiverCheck();
            require(r["rtlBufferReadbackBytes"].toInt() == 65536 && r["bufferCount"].toInt() == 8,
                    "Manual size or queue count missing");
            return QJsonObject{{"default_bytes", original}, {"manual_readback_bytes", 65536},
                               {"manual_buffer_count", 8}, {"initial_mode", initial}};
        });
        add(100, "Automatic sizing and live controls", [](UiSmokeState& s) {
            auto& c = *s.controller;
            activateCombo(s, "rxBufferMode", 1);
            c.setFftSize(32768);
            require(c.setSetting("display.fft_overlap_percent", 23.5), "Cannot set overlap");
            require(c.receiverCheck()["rtlBufferReadbackBytes"].toInt() == 32768,
                    "Automatic RTL buffer did not reach the driver");
            c.start();
            require(c.running() && !c.setRxBuffer("mode", 0) && !uiObject(s,"rxBufferMode")->property("enabled").toBool(),
                    "Buffer changes must be disabled during reception");
            return QJsonObject{{"fft_size", c.fftSize()}, {"overlap_percent", 23.5}};
        });
        add(6500, "New live spectra and continuity", [](UiSmokeState& s) {
            auto& c = *s.controller;
            const auto r = c.receiverCheck();
            const auto result = QJsonObject::fromVariantMap(r);
            s.window->grabWindow().save(QDir(s.directory).filePath("rx-buffers.png"));
            c.stop();
            if (r["fftFps"].toDouble() < 40 || r["spectrumFps"].toDouble() <= 0 ||
                r["sourceOverflows"].toULongLong() || r["lostSamples"].toULongLong() ||
                r["estimatedBufferMs"].toDouble() < 7.9 || r["estimatedBufferMs"].toDouble() > 8.1)
                throw CheckFailure("Check live spectrum timing, sample loss and device rate", result);
            return result;
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-releases")) {
        auto* engine=qmlEngine(window);
        auto* updates=engine ? engine->singletonInstance<ReleaseCheck*>(qmlTypeId("SDRX",1,0,"ReleaseCheck")) : nullptr;
        auto* client=updates ? ReleaseCheckTest::inject(updates) : nullptr;
        const auto latest=QStringLiteral("https://github.com/huskyyy177/SDRX/releases");
        const auto response=[latest](QString tag) {
            return QJsonObject{{"tag_name",tag},{"html_url",latest+"/tag/"+tag},{"draft",false},{"prerelease",false},
                {"published_at","2026-12-24T01:25:30Z"},{"body","## SDRX\n\n[Release notes](https://github.com/huskyyy177/SDRX)"}};
        };
        auto check=[client,updates](UiSmokeState& s,const QJsonObject& data,ReleaseCheck::State wanted) {
            client->body=QJsonDocument(data).toJson();
            invokeUi(uiObject(s,"checkForUpdates"),"clicked");
            require(updates->state()==ReleaseCheck::Checking && pumpUntil([&]{return updates->state()!=ReleaseCheck::Checking;}),
                    "Update request did not finish asynchronously");
            require(updates->state()==wanted && client->valid && !updates->checkedAt().isEmpty(),"Incorrect version status or request");
        };
        add(100,"show the update tab without making a request",[=](UiSmokeState& s){
            require(client && updates,"Missing release checker");
            invokeUi(uiObject(s,"settingsDialog"),"open");
            invokeUi(uiObject(s,"settingsCategory8"),"clicked");
            auto* settings=uiWindow(s,"settingsDialog");
            settings->resize(990,690);
            require(updates->state()==ReleaseCheck::Idle && !client->requests &&
                    uiObject(s,"releaseVersion")->property("text").toString().contains(QCoreApplication::applicationVersion()),
                    "Settings opened a connection or showed the wrong build");
            return QJsonObject{{"version",updates->currentVersion()}};
        });
        add(100,"offer only the official portable asset of a newer numeric release",[=](UiSmokeState& s){
            auto v=response("v2.10.0");
            const auto zip=QStringLiteral("SDRX-2.10.0-x64-portable.zip");
            const auto url=latest+"/download/v2.10.0/"+zip;
            QJsonObject asset{{"name",zip},{"size",99614720},{"state","uploaded"},{"browser_download_url",url}};
            v["assets"]=QJsonArray{asset};
            check(s,v,ReleaseCheck::Available);
            require(updates->latest()=="2.10.0" && updates->portableUrl()==QUrl(url) && updates->portableMiB()==95 &&
                uiObject(s,"openPortableDownload")->property("visible").toBool() && updates->notes()=="SDRX\n\nRelease notes",
                "Version, notes or official Windows asset mismatch");
            return QJsonObject{};
        });
        add(130,"reject other hosts and ignore drafts and prereleases",[=](UiSmokeState& s) {
            require(uiWindow(s,"settingsDialog")->grabWindow().save(QDir(s.directory).filePath("updates-fixture.png")),"Missing panel");
            auto v=response("v3.0.0");
            v["assets"]=QJsonArray{QJsonObject{{"name","SDRX-3.0.0-x64-portable.zip"},{"size",64000},
                {"state","uploaded"},{"browser_download_url","https://example.org/update.zip"}}};
            check(s,v,ReleaseCheck::Available);
            require(updates->portableUrl().isEmpty() && !uiObject(s,"openPortableDownload")->property("visible").toBool(),
                    "A third-party asset became downloadable");
            v["draft"]=true;check(s,v,ReleaseCheck::InvalidResponse);
            v["draft"]=false;v["prerelease"]=true;check(s,v,ReleaseCheck::InvalidResponse);
            check(s,response("v4.0.0-rc.1"),ReleaseCheck::InvalidResponse);
            check(s,response("v3.0.0/../other"),ReleaseCheck::InvalidResponse);
            check(s,{},ReleaseCheck::InvalidResponse);
            return QJsonObject{};
        });
        add(40,"distinguish the current and local-ahead builds and handle API limits",[=](UiSmokeState& s) {
            check(s,response(updates->currentVersion()),ReleaseCheck::Current);
            require(uiWindow(s,"settingsDialog")->grabWindow().save(QDir(s.directory).filePath("updates-current.png")),"Missing current state");
            check(s,response("v2.0.0"),ReleaseCheck::Ahead);
            client->status=429;client->redirect=QUrl(latest+"/tag/v3.1.0");
            check(s,{},ReleaseCheck::Available);
            require(updates->latest()=="3.1.0" && updates->portableUrl().isEmpty(),"Invalid release-page fallback");
            client->redirect=QUrl("https://example.org/tag/v4.1.0");
            check(s,{},ReleaseCheck::InvalidResponse);
            client->status=404;check(s,{},ReleaseCheck::NoRelease);
            return QJsonObject{};
        });
        add(40,"cancel a pending lookup without stale version or download data",[=](UiSmokeState& s) {
            client->status=200;
            invokeUi(uiObject(s,"checkForUpdates"),"clicked");
            const auto started=client->requests;
            updates->check();
            invokeUi(uiObject(s,"checkForUpdates"),"clicked");
            require(updates->state()==ReleaseCheck::Cancelled && client->requests==started && updates->latest().isEmpty() &&
                    updates->portableUrl().isEmpty() && updates->releaseUrl()==QUrl(latest),"Cancellation leaked a pending result");
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-github-update")) {
        add(80,"manual public GitHub release lookup",[](UiSmokeState& s) {
            invokeUi(uiObject(s,"settingsDialog"),"open");
            invokeUi(uiObject(s,"settingsCategory8"),"clicked");
            auto* r=qmlEngine(s.window)->singletonInstance<ReleaseCheck*>(qmlTypeId("SDRX",1,0,"ReleaseCheck"));
            invokeUi(uiObject(s,"checkForUpdates"),"clicked");
            require(r && pumpUntil([&]{return r->state()!=ReleaseCheck::Checking;},13500) && !r->checkedAt().isEmpty(),
                    "Release check never completed");
            auto summary=uiObject(s,"releaseSummary")->property("text").toString();
            require(!summary.isEmpty() && uiObject(s,"openReleasePage")->property("visible").toBool() &&
                    r->releaseUrl().toString().startsWith("https://github.com/huskyyy177/SDRX/releases"),
                    "Missing update status or recovery link");
            return QJsonObject{{"status",summary},{"latest",r->latest()},{"current",r->currentVersion()},
                {"live_release_received",!r->latest().isEmpty()}};
        });
        add(100,"show the live status and manual release link",[](UiSmokeState& s) {
            require(uiWindow(s,"settingsDialog")->grabWindow().save(QDir(s.directory).filePath("updates.png")),
                    "Missing update status image");
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }

    // The automated test connects only to a silent loopback proxy. Public
    // providers are contacted only with the explicit --verify-network-check.
    const bool offline = QCoreApplication::arguments().contains("--verify-network-timeout");
    if (offline || QCoreApplication::arguments().contains("--verify-network-check")) {
        auto* proxy=offline ? new QTcpServer(window) : nullptr;
        add(100,"open the manual network page and check for background traffic",[proxy](UiSmokeState& s) {
            if (proxy) {
                require(proxy->listen(QHostAddress::LocalHost),"Cannot bind local offline fixture");
                QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy,"127.0.0.1",proxy->serverPort()));
                s.controller->setSetting("display.language","en");
                s.controller->setSetting("display.ui_scale",1.3);
            }
            invokeUi(uiObject(s,"settingsDialog"),"open");
            invokeUi(uiObject(s,"settingsCategory7"),"clicked");
            auto* checks=qobject_cast<NetworkCheck*>(uiObject(s,"networkCheckModel"));
            require(checks && checks->total()==9 && !checks->pending() && checks->checkedAt().isEmpty(),
                    "Checks started without a user action");
            invokeUi(uiObject(s,"networkCheckAction"),"clicked");
            return QJsonObject{{"providers",checks->total()}};
        });
        add(120,"observe bounded TLS connections while RF reception continues",[proxy](UiSmokeState& s) {
            auto* checks=qobject_cast<NetworkCheck*>(uiObject(s,"networkCheckModel"));
            const auto before=s.controller->spectrumFrames();
            require(checks && pumpUntil([&]{return checks->pending()==0;},9500) && !checks->checkedAt().isEmpty()
                    && !checks->cancelled(),"Checks did not finish");
            const bool tls = QSslSocket::supportsSsl();
            if (proxy) require(proxy->hasPendingConnections()==tls && checks->reachable()==0 &&
                    (!tls || s.controller->spectrumFrames()>before), "Offline fixture did not isolate the network or RF stopped");
            QJsonArray rows;
            for (int i=0;i<checks->total();++i) {
                const auto item=checks->index(i);
                const auto status=item.data(NetworkCheck::Status).toInt();
                require(status>=NetworkCheck::Reachable && status<=NetworkCheck::Failed &&
                        item.data(NetworkCheck::ElapsedMs).toInt()>=0,"Missing connection result");
                if (proxy) require(status==(tls ? NetworkCheck::TimedOut : NetworkCheck::TlsError),
                                   "Unexpected offline connection state");
                rows.append(QJsonObject{{"provider",item.data(NetworkCheck::Provider).toString()},
                                        {"state",status},{"elapsed_ms",item.data(NetworkCheck::ElapsedMs).toInt()}});
            }
            require(s.controller->running(),"Network check stopped reception");
            return QJsonObject{{"reachable",checks->reachable()},{"results",rows}};
        });
        add(180,"cancel outstanding requests when closing settings",[](UiSmokeState& s) {
            auto* checks=qobject_cast<NetworkCheck*>(uiObject(s,"networkCheckModel"));
            auto* settings=uiWindow(s,"settingsDialog");
            require(settings->grabWindow().save(QDir(s.directory).filePath("network.png")),"Missing connection report");
            invokeUi(uiObject(s,"networkCheckAction"),"clicked");
            const bool outstanding=checks->pending()>0;
            settings->close();
            require(!checks->pending() && (!outstanding || checks->cancelled()),"Checks survived settings close");
            return QJsonObject{{"cancelled",checks->cancelled()}};
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-measurement-filter")) {
        const auto model=[](UiSmokeState& s) { return qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer()); };
        add(130,"enable a 700 Hz analysis notch on a muted WFM receiver",[](UiSmokeState& s) {
            s.window->resize(1440,940);
            auto& c=*s.controller;
            c.setDemoIndex(2);
            if (!c.running()) c.start();
            c.setSetting("display.show_sidebar",false);
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            auto* p=uiObject(s,"audioAnalyzerWorkspace");
            p->setProperty("reference",int(audio::Tap::Filtered));
            p->setProperty("filterNotch",700);
            p->setProperty("filterWidth",200);
            p->setProperty("average",4);
            p->setProperty("dbRange",100);
            invokeUi(uiObject(s,"audioSetup"),"clicked");
            return QJsonObject{};
        });
        add(110,"select the filter through the analysis settings",[](UiSmokeState& s) {
            activateCombo(s,"audioAnalysisFilter",4);
            return QJsonObject{};
        });
        add(1150,"measure attenuation without changing the reference or receiver",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(a && a->frame() && a->settings().filter.mode==audio::FilterMode::Notch,
                    "The selection did not reach the analysis worker");
            require(grabAudioScene(audioWindow(s)->contentItem()).save(QDir(s.directory).filePath("filter-panel.png")),
                    "Cannot read analysis filter panel");
            invokeUi(uiObject(s,"audioSetupPanel"),"close");
            a->zoom(0,.125);
            a->pin(700);
            const auto delta=a->markers().front().toMap()["delta"].toDouble();
            require(delta < -26. && !s.controller->settings()["audio.notch_enabled"].toBool(),"Wrong signal was filtered");
            const auto path=QDir(s.directory).filePath("notch.csv");
            require(a->exportSpectrum(QUrl::fromLocalFile(path)) && readBytes(path).contains(",notch,,,700,200"),
                    "Analysis conditions missing in CSV");
            return QJsonObject{{"notch_delta_db",delta}};
        });
        add(400,"display filtered spectrum at a 3 kHz span, then arm a tone test",[](UiSmokeState& s) {
            require(grabAudioScene(audioWindow(s)->contentItem()).save(QDir(s.directory).filePath("notch-response.png")),
                    "Cannot capture filtered signal");
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("page",4);
            invokeUi(uiObject(s,"audioToneArm"),"clicked");
            return QJsonObject{};
        });
        add(120,"confirm the tone meter bypasses analysis filtering",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(a->settings().filter.mode==audio::FilterMode::Off && a->settings().testHz>0,
                    "Tone meter could hide harmonics");
            return QJsonObject{};
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-audio-palette")) {
        const auto model=[](UiSmokeState& s) { return qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer()); };
        const auto water=[](UiSmokeState& s) { return qobject_cast<AudioPlot*>(uiObject(s,"audioChart1")); };
        add(130,"drive both views from a live stereo demo with a custom audio palette",[](UiSmokeState& s) {
            auto& c=*s.controller;
            s.window->resize(1520,970);
            c.setDemoIndex(2);
            if (!c.running()) c.start();
            c.setSetting("display.show_sidebar",false);
            require(c.setSetting("display.waterfall_low","#071529") &&
                    c.setSetting("display.waterfall_high","#ffcc53"),"Custom palette unavailable");
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            auto* p=uiObject(s,"audioAnalyzerWorkspace");
            p->setProperty("seconds",2);
            p->setProperty("fullScale",.5);
            p->setProperty("fft",2048);
            p->setProperty("reference",int(audio::Tap::Demodulated));
            return QJsonObject{};
        });
        add(1420,"read back the selected palette and zoom around the measured peak",[model,water](UiSmokeState& s) {
            auto* a=model(s);
            auto* w=water(s);
            require(a && w && pumpUntil([&]{return a->frame() && a->historyCount()>50 && w->accelerated();}),
                    "No live audio texture for color readback");
            a->setFrozen(true);
            // Choose a 0 to 4 kHz view. The 700 Hz peak should move from
            // x=2.92% to x=17.5% without new data or an extra transform.
            a->zoom(0,1./6);
            a->pin(700); a->pin(1300);
            return QJsonObject{{"rows_before",double(w->uploadedRows())}};
        });
        add(190,"read the scene graph directly and compare peak and floor colors",[model,water](UiSmokeState& s) {
            auto* w=water(s);
            const auto view=grabAudioScene(audioWindow(s)->contentItem());
            require(view.save(QDir(s.directory).filePath("custom-zoom.png")),"Cannot save custom audio view");
            const auto image=grabAudioScene(w);
            require(image.save(QDir(s.directory).filePath("waterfall-grid.png")),"Cannot save GPU grid");
            const double scale=double(image.width())/w->width();
            const auto width=w->width()-58,height=w->height()-34;
            const auto pixel=[&](double x,double y) {
                return image.pixelColor(qRound((44+x*width)*scale),qRound((11+y*height)*scale));
            };
            const auto high=pixel(.173,.193), low=pixel(.888,.193), empty=pixel(.888,.952);
            const auto details=QJsonObject{{"peak",high.name()},{"floor",low.name()},{"empty",empty.name()},
                {"rows_after",double(w->uploadedRows())},{"frequency_hz",model(s)->frame()->peakHz}};
            if (!(high.red()>170 && high.green()>120 && high.red()>high.blue()+80 &&
                    low.red()<high.red()-60 && empty.blue()>empty.red()))
                throw CheckFailure("Custom colors or projected peak location missing",details);
            return details;
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-audio-gpu")) {
        const auto model=[](UiSmokeState& s) { return qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer()); };
        const auto water=[](UiSmokeState& s) { return qobject_cast<AudioPlot*>(uiObject(s,"audioChart1")); };
        add(130,"prepare D3D11 audio waterfall with an isolated PCM input",[model](UiSmokeState& s) {
            if (s.controller->running()) s.controller->stop();
            s.window->resize(1440,930);
            s.controller->setSetting("display.show_sidebar",false);
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            invokeUi(uiObject(s,"audioFloat"),"clicked"); // explicitly dock before testing the GPU handoff
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("seconds",2);
            panel->setProperty("average",2);
            panel->setProperty("fullScale",.5);
            panel->setProperty("dbRange",100);
            model(s)->setRunning(true);
            return QJsonObject{};
        });
        add(160,"wrap the texture ring with a chirp, a gap and a known vertical line",[model,water](UiSmokeState& s) {
            auto* a=model(s);
            auto* plot=water(s);
            require(plot && pumpUntil([&]{return plot->accelerated();},2800),"Hardware audio surface not active");
            auto port=a->stream();
            const auto to=port->subscription();
            std::minstd_rand source(124);
            std::uniform_real_distribution<float> noise(-.0015f,.0015f);
            constexpr int frames=24576;
            std::vector<float> pcm(2*frames);
            double phase=0;
            for (int block=0; block<8; ++block) {
                for (int i=0; i<frames; ++i) {
                    const double t=double(block*frames+i)/48000.;
                    phase+=kTwoPi*(4400+2200*std::sin(kTwoPi*.78*t))/48000.;
                    const auto line=float(.18*std::sin(kTwoPi*(block>=6 ? 15000. : 9000.)*t));
                    pcm[2*i]=line+.17f*float(std::sin(phase))+.04f*float(std::sin(2*phase))+noise(source);
                    pcm[2*i+1]=line+.14f*float(std::cos(phase))+noise(source);
                }
                port->publish(to,pcm,{},0,block==6 ? audio::Boundary::SourceGap : audio::Boundary::None);
                const auto end=std::uint64_t(block+1)*frames;
                require(pumpUntil([&]{return a->frame() && a->frame()->end==end;}),"GPU fixture lost an input block");
            }
            a->setFrozen(true);
            require(pumpUntil([&]{return plot->uploadedRows()>=std::uint64_t(a->historyCount());}),"GPU did not consume all rows");
            require(plot->uploadedRows()==std::uint64_t(a->historyCount()),"GPU reuploaded unchanged live history");
            return QJsonObject{{"uploaded",double(plot->uploadedRows())},{"rows",a->historyCount()}};
        });
        add(140,"inspect positions of the live and pre-gap tones and interruption line",[water](UiSmokeState& s) {
            auto* plot=water(s);
            auto image=grabAudioScene(audioWindow(s)->contentItem());
            require(image.save(QDir(s.directory).filePath("audio-waterfall.png")),"No GPU waterfall image");
            const auto ratio=double(image.width())/s.window->width();
            const auto origin=plot->mapToScene({44,11});
            const double width=plot->width()-58,height=plot->height()-34;
            const auto color=[&](double x,double y){
                return image.pixelColor(qRound((origin.x()+x*width)*ratio),qRound((origin.y()+y*height)*ratio));
            };
            const auto peak=[&](double x, double y){
                int brightest=0;
                for (int i=-3;i<=3;++i) brightest=std::max(brightest,color(x+i/width,y).green());
                return brightest;
            };
            const int live=peak(15000./24000.,.21), old=peak(9000./24000.,.76);
            plot->zoomAt(44+.625*width,.5);
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("dbRange",80);
            require(live>150 && old>150 && peak(15000./24000.,.76)<live-50,"RHI waterfall frequency or time mapping failed");
            int gap=0;
            for (int i=0;i<height;++i) {
                const auto c=color(.83,i/height);
                if (c.red()>155 && c.red()>c.green()+60) ++gap;
            }
            require(gap>0,"RHI waterfall hid the sample interruption");
            return QJsonObject{{"new_green",live},{"old_green",old},{"gap_pixels",gap}};
        });
        add(180,"zoom and recolor without retransferring frozen data",[model,water](UiSmokeState& s) {
            const auto* a=model(s);
            require(water(s)->uploadedRows()==std::uint64_t(a->historyCount()) && near(a->highHz()-a->lowHz(),12000),
                    "Changing GPU uniforms uploaded PCM history again");
            invokeUi(uiObject(s,"audioFloat"),"clicked");
            return QJsonObject{};
        });
        add(300,"attach the texture to a new scene graph on undock",[model,water](UiSmokeState& s) {
            require(pumpUntil([&]{return water(s)->accelerated() && water(s)->uploadedRows()>=47;}),"No floating GPU texture");
            require(model(s)->frozen() && model(s)->historyCount()>47,"Undock lost the frozen frame");
            auto* window=qobject_cast<QQuickWindow*>(uiObject(s,"audioAnalyzerWindow"));
            require(window && grabAudioScene(window->contentItem()).save(QDir(s.directory).filePath("floating-zoom.png")),"No floating GPU capture");
            model(s)->setRunning(false);
            return QJsonObject{};
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-metrology")) {
        auto temp=std::make_shared<QTemporaryDir>();
        const auto model=[](UiSmokeState& s) { return qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer()); };
        add(90,"set up the internal two-tone source through the English input picker",[](UiSmokeState& s) {
            auto& c=*s.controller;
            c.setSetting("display.language","en");
            if (c.running()) c.stop();
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("page",4);
            invokeUi(uiObject(s,"audioInput"),"clicked");
            activateCombo(s,"audioSourceKind",5);
            activateCombo(s,"audioWave",2);
            uiObject(s,"audioInputClock")->setProperty("value",44100);
            require(uiObject(s,"audioInputApply")->property("label").toString()=="Apply input","Input translations missing");
            invokeUi(uiObject(s,"audioInputApply"),"clicked");
            return QJsonObject{};
        });
        add(460,"estimate IMD at 44.1 kHz and recover the previous input after a failed UDP bind",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->values()["imdState"].toInt()==4;}) && a->sampleRate()==44100,
                    "Dual tone reference did not lock: "+a->input()["error"].toString());
            const auto v=a->values();
            const auto f1=v["imdFirst"].toDouble(), f2=v["imdSecond"].toDouble();
            require(near(f1,1300,.02) && near(f2,1800,.02) && v["imdPercent"].toDouble()<.001,
                    "Unexpected tones or products");
            require(audioWindow(s)->grabWindow().save(QDir(s.directory).filePath("audio-imd.png")),"Missing dual tone plot");
            QUdpSocket occupied;
            require(occupied.bind(QHostAddress::LocalHost,0,QUdpSocket::DontShareAddress),"Cannot reserve the test port");
            const auto error=a->selectInput({{"kind",4},{"port",int(occupied.localPort())},{"rate",32000}});
            require(!error.isEmpty() && a->sampleRate()==44100 && a->input()["kind"].toInt()==5 &&
                    a->input()["error"].toString().isEmpty() && pumpUntil([&]{return a->frame() && a->frame()->averages>=2;}),
                    "Busy UDP port interrupted the previous source");
            invokeUi(uiObject(s,"audioClose"),"clicked");
            return QJsonObject{{"f1_hz",f1},{"f2_hz",f2},{"imd3_percent",v["imdPercent"].toDouble()}};
        });
        add(100,"capture a narrow carrier with sinusoidal phase modulation",[temp](UiSmokeState& s){
            auto& c=*s.controller;
            std::vector<cf32> iq(48000*6);
            for (std::size_t n=0;n<iq.size();++n) {
                const double t=kTwoPi*n/48000.;
                iq[n]=cf32(std::polar(.31,7130.375*t+.005*std::sin(165*t)));
            }
            const auto path=temp->filePath("pm.cf32");
            writeBytes(path,QByteArray::fromRawData(reinterpret_cast<const char*>(iq.data()),iq.size()*sizeof(cf32)));
            c.setMuted(true);
            require(c.loadRawFile(QUrl::fromLocalFile(path),48000,100e6,"cf32_le"),"Cannot load PM file");
            c.setActiveFrequency(100e6);
            c.setActiveMode(c.demodModes().indexOf("NFM"));
            c.setActiveBandwidth(12500);
            c.start();
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            uiWindow(s,"signalToolsDialog")->resize(1100,840);
            invokeUi(uiObject(s,"signalToolPage19"),"clicked");
            auto* offset=uiObject(s,"zoomOffset");
            offset->setProperty("value",7100);
            invokeUi(offset,"valueModified");
            activateCombo(s,"zoomVbw",4);
            return QJsonObject{};
        });
        add(850,"freeze the IF, change detector and open phase noise on the same samples",[](UiSmokeState& s){
            auto& c=*s.controller;
            require(pumpUntil([&]{return c.probeFrame()["zoom"].toMap()["videoHz"].toDouble()>0;},2500),
                    "No video filter history");
            c.holdInstrument(true);
            const auto before=c.probeFrame()["zoom"].toMap();
            activateCombo(s,"zoomDetector",2);
            activateCombo(s,"zoomMeasurement",1);
            const auto z=c.probeFrame()["zoom"].toMap();
            require(c.probeFrame()["hold"].toBool() && z["end"]==before["end"] && z["videoHz"]==before["videoHz"] &&
                    z["peakDb"]==before["peakDb"],"Frozen data or video history changed");
            require(z.contains("phaseNoise") && near(z["carrierHz"].toDouble(),100007130.375,.02),
                    "Missing SSB trace or counter frequency");
            return QJsonObject{{"carrier_hz",z["carrierHz"].toDouble()},{"rbw_hz",c.probeFrame()["rbw"].toDouble()},
                {"vbw_hz",z["videoHz"].toDouble()}};
        });
        add(120,"save phase offset in hertz, reject a false second tone and read power density",[temp](UiSmokeState& s){
            auto& c=*s.controller;
            auto* tool=uiWindow(s,"signalToolsDialog");
            require(tool->grabWindow().save(QDir(s.directory).filePath("counter.png")),"Missing frequency counter view");
            const auto path=temp->filePath("phase.csv");
            require(c.exportInstrument(QUrl::fromLocalFile(path)),"Unable to save phase trace");
            QFile csv(path);
            require(csv.open(QFile::ReadOnly) && csv.readLine().contains("phase_offset_hz,ssb_dbc_per_hz"),
                    "Missing SSB fields");
            double peak=-500,at=0;
            while (!csv.atEnd()) {
                const auto row=csv.readLine().trimmed().split(',');
                if (row.size()==9 && !row[8].isEmpty() && row[8].toDouble()>peak) {
                    peak=row[8].toDouble();
                    at=row[7].toDouble();
                }
            }
            require(near(at,165,1.6),"Incorrect phase modulation offset");
            activateCombo(s,"zoomMeasurement",2);
            require(!c.probeFrame()["zoom"].toMap().contains("imd"),"Spurious second tone");
            activateCombo(s,"zoomMeasurement",3);
            const auto z=c.probeFrame()["zoom"].toMap();
            require(z.contains("noise") && near(z["noise"].toDouble(),10*std::log10(.31*.31/2000.),.1),
                    "Incorrect noise normalization");
            tool->close();
            c.stop();
            return QJsonObject{{"pm_hz",at},{"density_dbfs_per_hz",z["noise"].toDouble()}};
        });
        scheduleNext(state);return;
    }

    if (QCoreApplication::arguments().contains("--verify-external-audio")) {
        const auto model=[](UiSmokeState& s) { return qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer()); };
        auto temp=std::make_shared<QTemporaryDir>();
        add(120,"open a native stereo file while the receiver is stopped",[temp](UiSmokeState& s) {
            if (s.controller->running()) s.controller->stop();
            require(temp->isValid(),"No directory for the numerical fixture");
            std::minstd_rand random(812);
            std::uniform_real_distribution<float> values(-.3f,.3f);
            std::vector<audio::Stereo> frames(96000*2);
            for (std::size_t i=0;i<frames.size();++i) {
                frames[i].left=values(random);
                frames[i].right=i<24 ? 0.f : frames[i-24].left*.5f;
            }
            const auto bytes=encodeAudioClip(frames,96000,false,96000);
            const auto path=temp->filePath("measurement.wav");
            writeBytes(path,QByteArray::fromRawData(reinterpret_cast<const char*>(bytes.data()),bytes.size()));
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("page",6);
            invokeUi(uiObject(s,"audioInput"),"clicked");
            activateCombo(s,"audioSourceKind",1);
            uiObject(s,"audioInputPanel")->setProperty("filePath",QUrl::fromLocalFile(path));
            activateCombo(s,"audioInputRelation",1);
            invokeUi(uiObject(s,"audioInputApply"),"clicked");
            panel->setProperty("clipEnabled",true);
            activateCombo(s,"audioResponseType",3);
            return QJsonObject{};
        });
        add(380,"measure uncorrected group delay at 96 kHz and preserve the valid input on a rejected file",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(a->sampleRate()==96000 && a->highHz()==48000 && !a->stream()->subscription(),
                "File clock or receiver isolation mismatch: "+a->input()["error"].toString());
            require(pumpUntil([&]{return a->frame() && a->frame()->averages>=8;}),"File did not supply a complete window");
            const auto& f=*a->frame();
            require(!f.impulse.empty() && f.impulse[2072]>.47 && f.groupDelayMs.size()==2049,
                    "Missing uncorrected impulse");
            auto deltas=f.groupDelayMs;
            std::erase_if(deltas,[](auto d){return !std::isfinite(d);});
            require(deltas.size()>1800,"Missing coherent bins");
            std::nth_element(deltas.begin(),deltas.begin()+deltas.size()/2,deltas.end());
            const auto delay=deltas[deltas.size()/2];
            require(near(delay,.25,.008),"Group delay used the wrong clock");
            require(!a->selectInput({{"kind",1},{"file",QUrl()}}).isEmpty() && a->sampleRate()==96000,
                    "Rejected input replaced the file");
            require(audioWindow(s)->grabWindow().save(QDir(s.directory).filePath("group-delay.png")),"Missing delay plot");
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("autoAlign",true);
            activateCombo(s,"audioResponseType",4);
            return QJsonObject{{"delay_ms",delay},{"bin_hz",f.binHz}};
        });
        add(430,"export a compensated H1 impulse, seek and capture a bounded clip",[model,temp](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->frame() && a->frame()->autoAligned && a->clipSeconds()>.3;}),
                    "Automatic alignment or clip retention failed");
            a->setFrozen(true);
            const auto delay=a->frame()->appliedDelay;
            require(near(delay,24,.02) && near(a->frame()->impulse.at(2048),.5,.01),"Incorrect delay compensation");
            const auto path=QDir(s.directory).filePath("impulse.csv");
            require(a->exportImpulse(QUrl::fromLocalFile(path)),"Failed to export the impulse");
            QFile csv(path);
            require(csv.open(QFile::ReadOnly),"Impulse export unavailable");
            const auto lines=csv.readAll().split('\n');
            require(lines.size()==4098 && lines[2049].startsWith("0,0,") &&
                lines[2049].trimmed().endsWith(",96000"),"Invalid time or frequency scale in impulse CSV");
            require(audioWindow(s)->grabWindow().save(QDir(s.directory).filePath("impulse.png")),"Missing impulse plot");
#ifdef _WIN32
            require(a->exportClip(QUrl::fromLocalFile(temp->filePath("clip.flac")),1,44100),"FLAC conversion unavailable");
#endif
            a->seekInput(1.75);
            require(!a->frozen() && a->input()["position"].toDouble()>=1.74,"Seek did not reset the analysis");
            return QJsonObject{{"compensated_frames",delay}};
        });
        add(430,"retain the last frame at end of file and reopen the converted FLAC",[model,temp](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->input()["ended"].toBool() && a->frame() && !a->saving();},4000),
                    "Missing end-of-file snapshot or unfinished conversion");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("page",0);
            panel->setProperty("autoAlign",false);
            panel->setProperty("clipEnabled",false);
#ifdef _WIN32
            const auto path=QUrl::fromLocalFile(temp->filePath("clip.flac"));
            const auto error=a->selectInput({{"kind",1},{"file",path},{"loop",true}});
            require(error.isEmpty() && a->sampleRate()==44100,"Native FLAC input failed: "+error);
            require(pumpUntil([&]{return a->frame() && a->frame()->binHz==44100./4096;}),"Missing FLAC data");
#endif
            return QJsonObject{{"rate",a->sampleRate()}};
        });
        add(100,"receive little-endian stereo PCM from a local process without opening an audio device",[model](UiSmokeState& s) {
            auto* a=model(s);
            QUdpSocket tx,port;
            require(port.bind(QHostAddress::LocalHost,0),"No test port available");
            const int number=port.localPort();
            port.close();
            const auto error=a->selectInput({{"kind",4},{"port",number},{"rate",32000},{"pcm16",true}});
            require(error.isEmpty(),"Local UDP input failed: "+error);
            QByteArray packet(256*4,0);
            for (int i=0;i<256;++i) {
                const auto value=qint16(8000*std::sin(kTwoPi*25*i/256));
                qToLittleEndian(value,packet.data()+4*i);
                qToLittleEndian(qint16(-value),packet.data()+4*i+2);
            }
            for (unsigned i=0;i<40;++i)
                require(tx.writeDatagram(packet,QHostAddress::LocalHost,quint16(number))==packet.size(),"Local UDP write failed");
            require(pumpUntil([&]{return a->frame() && near(a->frame()->peakHz,3125,.1);}) &&
                    a->frame()->levels.correlation<-.999 && !a->stream()->subscription(),"PCM clock, endian or stereo mismatch");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("page",6);
            panel->setProperty("filterMode",1);
            panel->setProperty("filterHigh",3000);
            const auto peak=a->frame()->peakHz;
            const auto result=a->selectInput({{"kind",5},{"rate",48000},{"wave",4}});
            require(result.isEmpty(),"Cannot select MLS: "+result);
            return QJsonObject{{"port",number},{"peak_hz",peak}};
        });
        add(400,"measure a low-pass filter against the internal MLS, then release the input",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->frame() && a->frame()->averages>=6;}),"MLS did not reach the analyzer");
            const auto& f=*a->frame();
            require(f.auxiliary.size()==2049 && near(f.auxiliary[256],-3.01,.1) && f.auxiliary[1024]<-25 &&
                    !f.impulse.empty() && !a->stream()->subscription() && !a->captureStream()->subscription(),
                    "Measurement filter did not preserve its reference or reached an external bus");
            const double cutoff=f.auxiliary[256];
            invokeUi(uiObject(s,"audioClose"),"clicked");
            require(!a->active() && a->input()["kind"].toInt()==0 && !a->collecting(),"Input was not released");
            return QJsonObject{{"cutoff_db",cutoff}};
        });
        scheduleNext(state);
        return;
    }

    if (QCoreApplication::arguments().contains("--verify-audio-response")) {
        const auto model=[](UiSmokeState& s) { return qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer()); };
        // Inject a known response into the analysis-only port. There is no
        // hardware producer or path from this test to the playback device.
        const auto inject=[](AudioAnalyzerModel* a) {
            std::minstd_rand source(57);
            std::uniform_real_distribution<float> sample(-.4f,.4f);
            std::vector<float> x(2*20480), y(x.size());
            for (std::size_t i=0; i<x.size(); i+=2) {
                x[i]=x[i+1]=sample(source);
                if (i>=12) y[i]=y[i+1]=.5f*x[i-12];
            }
            auto stream=a->stream();
            const auto to=stream->subscription();
            require(to.signal==audio::Tap::Filtered && to.reference==audio::Tap::Demodulated,
                    "Wrong input for known delay measurement");
            stream->publish(to,y,x);
            require(pumpUntil([&]{return a->frame() && a->frame()->end==x.size()/2;}),"Transfer data did not arrive");
        };
        add(130,"select filtered audio against demodulator output",[model](UiSmokeState& s) {
            s.window->resize(1370,840);
            if (s.controller->running()) s.controller->stop();
            s.controller->setSetting("display.show_sidebar",false);
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("tap",int(audio::Tap::Filtered));
            panel->setProperty("page",6);
            model(s)->setRunning(true);
            return QJsonObject{};
        });
        add(100,"resolve gain, phase and coherence for a 6-sample delay",[model,inject](UiSmokeState& s) {
            auto* a=model(s);
            inject(a);
            a->setFrozen(true);
            a->pin(3000);
            const auto& f=*a->frame();
            constexpr int bin=256;
            require(f.phaseDeg.size()==2049 && near(f.auxiliary[bin],-6.02,.08) &&
                    near(f.phaseDeg[bin],-135,.6) && f.coherence[bin]>.99,"Invalid complex H1 response");
            activateCombo(s,"audioResponseType",1);
            return QJsonObject{{"gain_db",f.auxiliary[bin]},{"phase_deg",f.phaseDeg[bin]},{"coherence",f.coherence[bin]}};
        });
        add(140,"export the wrapped phase and inspect the associated frequency bin",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(audioWindow(s)->grabWindow().save(QDir(s.directory).filePath("phase.png")),"Missing phase plot");
            const auto file=QDir(s.directory).filePath("response.csv");
            require(a->exportSpectrum(QUrl::fromLocalFile(file)),"Could not export H1");
            QFile csv(file);
            require(csv.open(QFile::ReadOnly),"Missing H1 CSV");
            const auto lines=csv.readAll().split('\n');
            const auto names=lines.front().split(',');
            const int column=names.indexOf("H1_phase_deg");
            require(column>0 && lines.size()>257 && near(lines[257].split(',').value(column).toDouble(),-135,.6),
                    "Missing phase in CSV");
            activateCombo(s,"audioResponseType",2);
            return QJsonObject{};
        });
        add(140,"switch from complex response to two-channel STFT",[](UiSmokeState& s) {
            require(audioWindow(s)->grabWindow().save(QDir(s.directory).filePath("coherence.png")),"Missing coherence plot");
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("page",0);
            return QJsonObject{};
        });
        add(100,"distinguish newest raw STFT pair from frozen Welch estimate",[model,inject](UiSmokeState& s) {
            auto* a=model(s);
            inject(a);
            a->setHistoryIndex(0);
            require(a->reviewing() && a->historyAge()==0 && a->spectrum()==a->history().front()->bins
                    && a->referenceSpectrum()==a->history().front()->reference && !a->referenceSpectrum().empty()
                    && a->referenceSpectrum()!=a->frame()->reference,"Newest raw pair was replaced with the Welch spectrum");
            a->leaveReview();
            require(a->frozen() && !a->reviewing() && a->referenceSpectrum()==a->frame()->reference,
                    "Unable to return to the frozen mean");
            a->setRunning(false);
            return QJsonObject{};
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-tap-recording")) {
        const auto model=[](UiSmokeState& s) { return qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer()); };
        const auto path=QDir(state->directory).absoluteFilePath("连续-"+QUuid::createUuid().toString(QUuid::Id128)+".flac");
        add(130,"choose continuous FLAC for the pre-emphasis WFM tap",[](UiSmokeState& s) {
            s.window->resize(1370,895);
            auto& c=*s.controller;
            c.setDemoIndex(2);
            c.setMuted(true);
            c.setSetting("display.show_sidebar",false);
            c.start();
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("tap",int(audio::Tap::Demodulated));
            panel->setProperty("continuous",true);
            panel->setProperty("lossless",true);
            invokeUi(uiObject(s,"audioClip"),"clicked");
            return QJsonObject{};
        });
        add(850,"start the independent take without enabling replay history",[model,path](UiSmokeState& s) {
            auto* a=model(s);
            require(a && pumpUntil([&]{return a->frame()!=nullptr;}),"No tap input");
            require(uiObject(s,"audioCaptureStart")->property("enabled").toBool(),"Continuous UI unavailable");
            require(audioWindow(s)->grabWindow().save(QDir(s.directory).filePath("record-panel.png")),"Missing panel capture");
            invokeUi(uiObject(s,"audioClipPanel"),"close");
            require(!a->settings().retainAudio && a->startCapture(QUrl::fromLocalFile(path)),"Failed to start tap take");
            return QJsonObject{};
        });
        add(300,"change FFT subscription to muted monitor while recording demodulator output",[model](UiSmokeState& s) {
            require(model(s)->capture()["recording"].toBool(),"Take stopped early");
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("tap",int(audio::Tap::Monitor));
            return QJsonObject{};
        });
        add(450,"freeze the display but continue writing live samples",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(a->captureStream()->subscription().signal==audio::Tap::Demodulated &&
                    a->stream()->subscription().signal==audio::Tap::Monitor && a->frame() &&
                    a->frame()->levels.left.peakDb < -180,"Subscriptions were not independent");
            a->setFrozen(true);
            return QJsonObject{{"start_s",a->capture()["seconds"].toDouble()}};
        });
        add(710,"stop with the record control and inspect the finalized FLAC sample count",[model,path](UiSmokeState& s) {
            auto* a=model(s);
            require(a->frozen() && a->capture()["seconds"].toDouble()>1,"Freezing paused the file writer");
            QString error;
            QObject context;
            QObject::connect(a,&AudioAnalyzerModel::captureFinished,&context,
                [&](const QString&,const QString& e,int,double){error=e;});
            invokeUi(uiObject(s,"audioClip"),"clicked");
            require(pumpUntil([&]{return !a->capture()["busy"].toBool();},15000),"FLAC conversion timed out");
            require(error.isEmpty(),error);
            QFile out(path);
            require(out.open(QFile::ReadOnly),"No final FLAC");
            const auto header=out.read(42);
            require(header.size()==42 && header.startsWith("fLaC") && !QFileInfo::exists(path+".partial.wav"),
                    "Missing FLAC header or staging file was left behind");
            const auto stream=qFromBigEndian<quint64>(header.constData()+18);
            const auto count=stream&((1ull<<36)-1);
            require((stream>>44)==48000 && near(count/48000.,a->capture()["seconds"].toDouble(),1./48000.),
                    "Encoded duration differs from the tap clock");
            return QJsonObject{{"samples",double(count)},{"bytes",out.size()},{"file",path}};
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-audio-reference")) {
        const auto model = [](UiSmokeState& s) {
            auto* a = qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer());
            require(a, "Missing audio analyzer");
            return a;
        };
        add(130,"arm a numerical reference with no receiver or sound card",[](UiSmokeState& s) {
            s.window->resize(1440,940);
            if (s.controller->running()) s.controller->stop();
            s.controller->setSetting("display.show_sidebar",false);
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            invokeUi(uiObject(s,"audioFloat"),"clicked"); // explicitly dock before the frozen-snapshot test
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("page",4);
            panel->setProperty("clipEnabled",true);
            panel->setProperty("reference",int(audio::Tap::Demodulated));
            panel->setProperty("testHz",997);
            panel->setProperty("fullScale",.5);
            panel->setProperty("fft",8192);
            return QJsonObject{};
        });
        add(130,"select internal source from the tone meter",[](UiSmokeState& s) {
            auto* check=qobject_cast<QQuickItem*>(uiObject(s,"audioInternalSource"));
            require(check && check->isVisible() && check->isEnabled(), "Internal source unavailable");
            clickPoint(check,{12,check->height()/2});
            return QJsonObject{};
        });
        add(1150,"measure 997 Hz plus 1 percent harmonic, verify signal isolation",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->frame() && a->frame()->tone.state==audio::ToneState::Locked;}),
                    "Internal reference did not lock");
            require(!s.controller->running() && !s.controller->audioRunning() && !a->stream()->subscription(),
                    "Internal reference activated a receiver or real PCM subscription");
            require(a->settings().generator.enabled && !a->settings().retainAudio && a->clipSeconds()==0 &&
                    !uiObject(s,"audioClip")->property("enabled").toBool() &&
                    !a->exportClip(QUrl::fromLocalFile(QDir(s.directory).filePath("invalid.wav")),1,48000),
                    "Reference could be exported as audio");
            const auto& f=*a->frame();
            const auto t=f.tone;
            require(f.reference.empty() && near(t.frequencyHz,997,.02) && near(f.levels.left.rmsDb,-15.01,.04)
                    && near(t.thdPercent,1.,.02) && near(t.sinadDb,40.,.15)
                    && near(t.snrDb,65.8,1.5) && near(t.thdnPercent,1.,.025),"Incorrect reference measurements");
            require(audioWindow(s)->grabWindow().save(QDir(s.directory).filePath("internal-reference.png")),"Cannot capture tone test");
            invokeUi(uiObject(s,"audioToneArm"),"clicked");
            return QJsonObject{{"frequency_hz",t.frequencyHz},{"thd_percent",t.thdPercent},
                               {"snr_db",t.snrDb},{"sinad_db",t.sinadDb},{"thdn_percent",t.thdnPercent}};
        });
        add(100,"disarm without leaving a stale reading, then select live filtered PCM",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(!a->collecting() && !a->frame() && !a->stream()->subscription(),"Disarmed reference still live");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("page",0);
            panel->setProperty("tap",int(audio::Tap::Filtered));
            panel->setProperty("fft",4096);
            s.controller->setDemoIndex(2);
            s.controller->setMuted(true);
            s.controller->start();
            return QJsonObject{};
        });
        add(710,"change noise reduction during a synchronized A to B measurement",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->frame() && a->clipSeconds()>.5;}),"No live signal after reference");
            require(a->frame()->delay==0 && s.controller->setSetting("audio.noise_reduction",true),"Could not enable NR");
            return QJsonObject{};
        });
        add(780,"freeze after the latency change and stop the RF stream",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->frame() && a->frame()->delay==512 && a->clipSeconds()>.35;}),
                    "Missing aligned output after enabling NR");
            a->setHistoryIndex(2);
            const auto end=a->frame()->end;
            const auto seconds=a->clipSeconds();
            require(seconds>0 && seconds<a->historyAge()+double(end)/48000.-.25 && a->values()["gaps"].toInt()>0,
                    "Cached audio crossed a DSP transition");
            s.controller->stop();
            require(a->frozen() && a->frame() && a->frame()->end==end && a->clipSeconds()==seconds
                    && !a->collecting() && !a->stream()->subscription(),"Frozen selection was lost on stop");
            invokeUi(uiObject(s,"audioFloat"),"clicked");
            return QJsonObject{{"available_after_stop_s",seconds},{"latency_frames",512}};
        });
        add(210,"keep the stopped snapshot on undock and release it on close",[model](UiSmokeState& s) {
            auto* a=model(s);
            require(a->frozen() && a->historyIndex()==2 && a->clipSeconds()>0 && !a->collecting(),
                    "Undocking discarded a stopped capture");
            auto* window=qobject_cast<QQuickWindow*>(uiObject(s,"audioAnalyzerWindow"));
            require(window && window->grabWindow().save(QDir(s.directory).filePath("stopped-review.png")),"Missing stopped review");
            invokeUi(uiObject(s,"audioClose"),"clicked");
            require(!a->active() && !a->frame() && a->historyCount()==0,"Closed snapshot was retained");
            return QJsonObject{};
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-audio-clips")) {
        const auto model = [](UiSmokeState& s) {
            return qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer());
        };
        const auto capturePanel = [](UiSmokeState& s,const char* name) {
            require(audioWindow(s)->grabWindow().save(QDir(s.directory).filePath(QString(name)+".png")),"No audio clip image");
        };
        add(130,"use the light theme, filtered channel and optional audio history",[model](UiSmokeState& s) {
            s.window->resize(1380,860);
            auto& controller=*s.controller;
            controller.setSetting("display.theme",1);
            controller.setSetting("display.ui_scale",1.15);
            controller.setSetting("display.show_sidebar",false);
            if (!controller.running()) controller.start();
            invokeUi(uiObject(s,"openAudioAnalyzer"),"triggered");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            panel->setProperty("tap",int(audio::Tap::Filtered));
            panel->setProperty("reference",int(audio::Tap::Demodulated));
            panel->setProperty("clipEnabled",true);
            panel->setProperty("page",5);
            require(model(s)!=nullptr,"Missing audio clip model");
            return QJsonObject{};
        });
        add(1450,"inspect ACF and resample a fixed one-second clip to stereo WAV",[model,capturePanel](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->clipSeconds()>1.1;}),"No retained PCM from filtered tap");
            const auto* f=a->frame();
            require(f && f->auxiliary.size()==a->settings().fftSize && near(f->auxiliary.front(),1,1e-5),"No normalized ACF");
            capturePanel(s,"acf-light");
            a->setFrozen(true);
            const auto path=QDir(s.directory).filePath("clip-16k.wav");
            require(a->exportClip(QUrl::fromLocalFile(path),1,16000) && pumpUntil([&]{return !a->saving();},5000),"WAV worker failed");
            QFile wav(path);
            require(wav.open(QFile::ReadOnly),"No saved audio");
            const auto bytes=wav.readAll();
            const auto payload=bytes.indexOf("data")+8;
            require(bytes.startsWith("RIFF") && payload>8 && bytes.size()-payload==16000*4,"Incorrect resampled WAV duration");
            invokeUi(uiObject(s,"audioClip"),"clicked");
            return QJsonObject{{"available_seconds",a->clipSeconds()}};
        });
        add(120,"encode selected stereo interval with the native Windows FLAC encoder",[model,capturePanel](UiSmokeState& s) {
            auto* a=model(s);
            capturePanel(s,"clip-options");
            invokeUi(uiObject(s,"audioClipPanel"),"close");
            const auto path=QDir(s.directory).filePath("clip-48k.flac");
            QString error;
            QObject context;
            QObject::connect(a,&AudioAnalyzerModel::clipFinished,&context,[&](const QString& e){error=e;});
            require(a->exportClip(QUrl::fromLocalFile(path),1,48000) && pumpUntil([&]{return !a->saving();},10000),"FLAC worker timed out");
            require(error.isEmpty(),error);
            QFile flac(path);
            require(flac.open(QFile::ReadOnly) && flac.size()>42 && flac.read(4)=="fLaC","Missing FLAC stream");
            return QJsonObject{{"bytes",flac.size()}};
        });
        add(100,"change the active lag trace and retranslate channel selectors",[](UiSmokeState& s) {
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("cepstrum",true);
            s.controller->setSetting("display.language","en");
            return QJsonObject{};
        });
        add(620,"ensure the live cepstrum and displayed tap labels agree after a locale switch",[model,capturePanel](UiSmokeState& s) {
            auto* a=model(s);
            require(a->frame() && a->frame()->auxiliary.size()==a->settings().fftSize/2,"Missing cepstrum");
            capturePanel(s,"cepstrum-en");
            require(uiObject(s,"audioTapSelect")->property("currentIndex").toInt()==1 &&
                    uiObject(s,"audioReference")->property("currentIndex").toInt()==1,"Translated selections diverged from DSP");
            return QJsonObject{};
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-audio-analyzer")) {
        const auto model = [](UiSmokeState& s) {
            auto* result = qobject_cast<AudioAnalyzerModel*>(s.controller->audioAnalyzer());
            require(result != nullptr,"Missing audio analyzer");
            return result;
        };
        const auto grab = [](UiSmokeState& s, const char* name, bool floating = true) {
            auto* window = audioWindow(s);
            require(window == (floating ? uiWindow(s,"audioAnalyzerWindow") : s.window.data()),"Wrong audio window");
            const auto image = window->grabWindow();
            require(!image.isNull() && image.save(QDir(s.directory).filePath(QString(name)+".png")),"Cannot capture audio panel");
        };
        add(150,"open audio beside the local stereo demo",[model](UiSmokeState& s) {
            s.window->resize(1440,900);
            require(!model(s)->collecting() && !model(s)->stream()->subscription(),"Audio analysis started while hidden");
            auto& c = *s.controller;
            c.setDemoIndex(2);
            c.setMuted(true);
            c.start();
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            require(uiObject(s,"audioAnalyzerWorkspace")->property("visible").toBool(),"Missing audio workspace");
            return QJsonObject{};
        });
        add(160,"move and resize both tools independently and reuse the open analyzer",[](UiSmokeState& s) {
            const auto mainGeometry=s.window->geometry();
            auto* audio=uiWindow(s,"audioAnalyzerWindow");
            auto* panel=uiObject(s,"audioAnalyzerWorkspace");
            invokeUi(uiObject(s,"settingsDialog"),"open");
            auto* settings=uiWindow(s,"settingsDialog");
            for (auto* tool : {audio,settings}) {
                require(tool!=s.window && tool->isTopLevel() && !tool->transientParent() &&
                        tool->modality()==Qt::NonModal && !(tool->flags() & Qt::FramelessWindowHint),
                        "A tool is not an independent, framed desktop window");
                auto before=tool->geometry();
                tool->setPosition(before.topLeft()+QPoint(17,21));
                tool->resize(before.size()+QSize(30,12));
                require(tool->geometry().topLeft()!=before.topLeft() && tool->size()!=before.size(),
                        "A tool ignored a geometry change");
            }
            require(s.window->geometry()==mainGeometry && audio!=settings && audioWindow(s)==audio,
                    "Tools changed the receiver geometry or shared a window");
            invokeUi(uiObject(s,"settingsCategory7"),"clicked");
            auto* check=qobject_cast<NetworkCheck*>(uiObject(s,"networkCheckModel"));
            require(check && check->total()>0 && !check->pending() && check->checkedAt().isEmpty() &&
                    uiObject(s,"networkCheckAction")->property("visible").toBool(),"Missing manual network check");
            const auto position=audio->position();
            invokeUi(uiObject(s,"openAudioAnalyzer"),"triggered");
            require(audioWindow(s)==audio && panel==uiObject(s,"audioAnalyzerWorkspace") &&
                    audio->position()==position && settings->isVisible(),"Reopening replaced the workspace");
            settings->close();
            return QJsonObject{{"independent_tools",2},{"providers",check->total()}};
        });
        add(1250,"inspect live spectrum and scope, pin a frequency and freeze a historical row",[model,grab](UiSmokeState& s) {
            auto* a=model(s);
            require(pumpUntil([&]{return a->frame() && a->historyCount()>12;}),"No live STFT history");
            require(a->collecting() && s.window->property("audioMode").toInt()==2 &&
                    uiObject(s,"receiverSpectrum")->property("visible").toBool(),"Opening audio hid the RF spectrum");
            grab(s,"overview");
            auto* spectrum=qobject_cast<AudioPlot*>(uiObject(s,"audioChart0"));
            auto* waterfall=qobject_cast<AudioPlot*>(uiObject(s,"audioChart1"));
            require(spectrum && waterfall && waterfall->height()>65,"Charts are missing or clipped");
            spectrum->select(130,50);
            spectrum->zoomAt(130,.4);
            waterfall->select(160,34);
            require(a->frozen() && a->historyIndex()>0 && a->markers().size()==2 &&
                    a->highHz()-a->lowHz()<12000,"Missing markers, zoom or historical slice");
            return QJsonObject{{"history_rows",a->historyCount()},{"age_s",a->historyAge()}};
        });
        add(150,"export the selected slice and switch to free-floating PSD",[model,grab](UiSmokeState& s) {
            auto* a=model(s);
            grab(s,"history");
            const auto file=QDir(s.directory).filePath("slice.csv");
            require(a->exportSpectrum(QUrl::fromLocalFile(file)),"Cannot export the inspected slice");
            QFile csv(file);
            require(csv.open(QFile::ReadOnly) && csv.readAll().count('\n')==qsizetype(a->settings().fftSize/2+2),
                    "Missing bins in audio export");
            a->setFrozen(false);
            a->clearMarkers();
            invokeUi(uiObject(s,"audioPeakHold"),"clicked");
            invokeUi(uiObject(s,"audioPsd"),"clicked");
            invokeUi(uiObject(s,"openAudioAnalyzer"),"triggered");
            return QJsonObject{};
        });
        add(520,"verify a floating Welch spectrum and open its settings",[model,grab](UiSmokeState& s) {
            auto* a=model(s);
            require(s.window->property("audioMode").toInt()==2 && a->settings().density && a->frame(),"No floating PSD");
            grab(s,"floating",true);
            invokeUi(uiObject(s,"audioSetup"),"clicked");
            return QJsonObject{};
        });
        add(180,"exercise the window and measurement controls",[grab](UiSmokeState& s) {
            grab(s,"settings",true);
            activateCombo(s,"audioWindowFunction",3);
            invokeUi(uiObject(s,"audioSetupPanel"),"close");
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("page",4);
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("testHz",700);
            invokeUi(uiObject(s,"audioToneArm"),"clicked");
            return QJsonObject{};
        });
        add(720,"verify gated tone readouts then enter the full-screen stereo page",[model,grab](UiSmokeState& s) {
            auto* a=model(s);
            require(a->settings().testHz==700 && a->settings().window==WindowType::BlackmanHarris &&
                a->frame() && a->frame()->tone.state!=audio::ToneState::Off,"Tone test was not armed");
            grab(s,"tone",true);
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("page",3);
            invokeUi(uiObject(s,"audioFullscreen"),"clicked");
            return QJsonObject{};
        });
        add(300,"inspect stereo and change to the transfer view",[model,grab](UiSmokeState& s) {
            require(s.window->property("audioMode").toInt()==3 && !model(s)->settings().testHz,"Full screen failed or tone test left enabled");
            grab(s,"stereo",true);
            invokeUi(uiObject(s,"audioFullscreen"),"clicked");
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("page",6);
            s.controller->setSetting("display.language","en");
            return QJsonObject{};
        });
        add(550,"confirm synchronized transfer data, then dock at minimum size",[model,grab](UiSmokeState& s) {
            const auto* f=model(s)->frame();
            require(f && !f->coherence.empty() && !f->reference.empty(),"No paired spectra");
            grab(s,"transfer-en",true);
            s.window->resize(1080,720);
            uiObject(s,"audioAnalyzerWorkspace")->setProperty("page",2);
            invokeUi(uiObject(s,"audioFloat"),"clicked");
            return QJsonObject{};
        });
        add(400,"inspect scope and close analysis without stopping reception",[model,grab](UiSmokeState& s) {
            auto* a=model(s);
            grab(s,"scope-small",false);
            require(a->collecting() && uiObject(s,"audioTrigger")->property("visible").toBool(),"Trigger controls missing");
            invokeUi(uiObject(s,"audioClose"),"clicked");
            require(!a->collecting() && !a->stream()->subscription() && s.controller->running(),"Closing did not release just analysis");
            invokeUi(uiObject(s,"audioAnalyzerButton"),"clicked");
            auto* window=uiWindow(s,"audioAnalyzerWindow");
            require(audioWindow(s)==window && s.window->property("audioMode").toInt()==2,
                    "Reopening after docking replaced the main display");
            window->close();
            require(!a->active() && s.controller->running() && !s.window->property("audioMode").toInt(),
                    "Native close did not release analysis");
            s.controller->stop();
            return QJsonObject{};
        });
        scheduleNext(state); return;
    }

    if (QCoreApplication::arguments().contains("--verify-signal-examples")) {
        const auto open=[](UiSmokeState& s,const QString& name) {
            auto& c=*s.controller;
            if (c.running()) c.stop();
            c.setMuted(true);
            const auto path=QDir(QCoreApplication::applicationDirPath()).filePath("demo/"+name+".sigmf-meta");
            require(c.loadSigMfFile(QUrl::fromLocalFile(path)),"Cannot open the packaged SigMF pair");
            c.setActiveFrequency(95e6);
            c.setActiveMode(c.demodModes().indexOf("NFM"));
            c.setActiveBandwidth(16000);
            c.start();
        };
        add(100,"load the bundled pulse-shaped 16QAM via SigMF",[open](UiSmokeState& s) {
            s.controller->setSetting("display.language","en");
            open(s,"vsa-16qam");
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            uiWindow(s,"signalToolsDialog")->resize(1220,940);
            invokeUi(uiObject(s,"signalToolPage20"),"clicked");
            uiObject(s,"vectorBaud")->setProperty("value",4800);
            activateCombo(s,"vectorMode",4);
            activateCombo(s,"vectorFilter",1);
            return QJsonObject{};
        });
        add(680,"measure the matched RRC example and change to the multicarrier source",[open](UiSmokeState& s) {
            auto& c=*s.controller;
            require(pumpUntil([&]{return c.probeFrame()["state"].toInt()==4;},2000),"16QAM example did not lock");
            const auto f=c.probeFrame();
            require(f["mode"].toInt()==4 && near(f["offset"].toDouble(),73,.2) &&
                near(f["baud"].toDouble(),4800,.01) && f["evm"].toDouble()<3,"Unexpected RRC fixture measurement");
            require(uiWindow(s,"signalToolsDialog")->grabWindow().save(QDir(s.directory).filePath("qam-rrc.png")),
                    "Missing 16QAM example view");
            open(s,"ofdm-pilots");
            invokeUi(uiObject(s,"signalToolPage22"),"clicked");
            activateCombo(s,"ofdmSection",1);
            uiObject(s,"ofdmPilots")->setProperty("text","-24,-8,8,24:-1");
            activateCombo(s,"ofdmModulation",4);
            return QJsonObject{{"baud",f["baud"].toDouble()},{"evm_pct",f["evm"].toDouble()},
                {"offset_hz",f["offset"].toDouble()},{"symbols",f["count"].toInt()}};
        });
        add(1000,"recover the negative two-bin offset and exclude the nulls from 16QAM data",[](UiSmokeState& s) {
            auto& c=*s.controller;
            require(pumpUntil([&]{return c.probeFrame()["tracking"].toInt()==4;},2300),"Packaged pilot example failed");
            c.holdInstrument(true);
            const auto f=c.probeFrame();
            QJsonObject result{{"integer",f["integer"].toInt()},{"total_hz",f["totalHz"].toDouble()},
                {"fractional_hz",f["offset"].toDouble()},{"bins",f["dataCount"].toInt()},
                {"evm_pct",f["evm"].toDouble()},{"symbols",f["symbols"].toInt()}};
            if (f["useful"].toInt()!=256 || f["prefix"].toInt()!=32 || f["integer"].toInt()!=-2 ||
                !near(f["totalHz"].toDouble(),-347,1.) || f["dataCount"].toInt()!=43 ||
                !f.contains("evm") || f["evm"].toDouble()>=5 || c.ofdmCarrier(13).contains("evm"))
                throw CheckFailure("Incorrect 16QAM OFDM example grid",result);
            return result;
        });
        add(120,"capture the pilot controls and channel profile in English",[](UiSmokeState& s) {
            require(uiWindow(s,"signalToolsDialog")->grabWindow().save(QDir(s.directory).filePath("pilot-grid.png")),
                    "Missing OFDM example view");
            s.controller->stop();
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-scf-focus")) {
        auto temp=std::make_shared<QTemporaryDir>();
        add(90,"open a 4800 Bd source between the coarse cycle-frequency rows",[temp](UiSmokeState& s) {
            auto& c=*s.controller;
            if (c.running()) c.stop();
            c.setMuted(true);
            std::mt19937 data(246);
            std::vector<cf32> x(48000*6);
            cf32 z{};
            for (std::size_t i=0;i<x.size();++i) {
                if (!(i%10)) z={(data()&1) ? .23f : -.23f,(data()&1) ? .23f : -.23f};
                x[i]=z*cf32(std::polar(1.,kTwoPi*82.75*i/48000.));
            }
            const auto path=temp->filePath("off-grid.cf32");
            writeBytes(path,QByteArray::fromRawData(reinterpret_cast<const char*>(x.data()),x.size()*sizeof(cf32)));
            require(c.loadRawFile(QUrl::fromLocalFile(path),48000,100e6,"cf32_le"),"Cannot load fine SCF fixture");
            c.setActiveFrequency(100e6);
            c.setActiveMode(c.demodModes().indexOf("NFM"));
            c.setActiveBandwidth(10000);
            c.start();
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            uiWindow(s,"signalToolsDialog")->resize(1220,1010);
            invokeUi(uiObject(s,"signalToolPage22"),"clicked");
            activateCombo(s,"ofdmSection",2);
            return QJsonObject{};
        });
        add(850,"focus on 4800 Hz and check the slice and CSV origin",[](UiSmokeState& s) {
            auto& c=*s.controller;
            require(pumpUntil([&]{return c.probeFrame()["scf"].toMap()["bins"].toInt()==128;},2000),"Missing overview");
            c.holdInstrument(true);
            const auto end=c.probeFrame()["endSample"].toULongLong();
            const double coarse=c.probeFrame()["scf"].toMap()["alphaStep"].toDouble();
            activateCombo(s,"scfRange",3);
            auto* focus=uiObject(s,"scfFocusHz");
            focus->setProperty("value",4800);
            invokeUi(focus,"valueModified");
            require(pumpUntil([&]{return c.probeFrame()["scf"].toMap()["averages"].toInt()==256;},2500),
                    "Missing focused estimate on held IQ");
            const auto map=c.probeFrame()["scf"].toMap();
            const auto point=c.inspectScf(64,64);
            const auto column=c.scfSlice(64,true,true);
            require(near(coarse,93.75,.001) && near(point["alpha"].toDouble(),4800.29296875,.00001) &&
                column.size()==256 && near(column[128].toDouble(),point["alpha"].toDouble(),1.e-6) &&
                point["msc"].toDouble()>.7 && end==c.probeFrame()["endSample"].toULongLong(),
                "Focused alpha or MSC does not match the source");
            const auto path=QDir(s.directory).filePath("focused.csv");
            require(c.exportScf(QUrl::fromLocalFile(path)),"Cannot export focused SCF");
            QFile csv(path);
            require(csv.open(QFile::ReadOnly) && csv.readLine().contains("smoothing,frequency_bins") &&
                near(csv.readLine().split(',').first().toDouble(),column[0].toDouble(),.0001),"CSV lost the focused origin");
            activateCombo(s,"scfMetric",1);
            activateCombo(s,"scfSlice",2);
            return QJsonObject{{"end_sample",qint64(end)},{"coarse_hz",coarse},{"step_hz",map["alphaStep"].toDouble()},
                {"alpha_hz",point["alpha"].toDouble()},{"msc",point["msc"].toDouble()},{"first_hz",column[0].toDouble()}};
        });
        add(180,"pin the central cycle peak on the rendered map",[](UiSmokeState& s) {
            const auto result=captureScf(s,true);
            auto* plot=qobject_cast<QQuickItem*>(uiObject(s,"scfHeatmap"));
            clickPoint(plot,{plot->width()*64.5/128,plot->height()*63.5/128});
            require(uiObject(s,"ofdmView")->property("pinned").toMap()["row"].toInt()==64,"Cursor did not pin the selected row");
            return result;
        });
        add(120,"send the selected cycle frequency to the VSA and recover the carrier",[](UiSmokeState& s) {
            auto& c=*s.controller;
            const auto end=c.probeFrame()["endSample"].toULongLong();
            auto* button=uiObject(s,"scfTryClock");
            require(button->property("enabled").toBool(),"Selected clock is unavailable");
            invokeUi(button,"clicked");
            require(pumpUntil([&]{return c.probeFrame()["state"].toInt()==4;},2000),"VSA could not use the selected cyclic peak");
            const auto v=c.probeFrame();
            require(v["hold"].toBool() && v["endSample"].toULongLong()==end && v["samples"].toInt()==32768 &&
                v["mode"].toInt()==2 && near(v["offset"].toDouble(),82.75,.2) &&
                uiObject(s,"vectorBaud")->property("value").toInt()==4800,"VSA changed the capture or selected the wrong clock");
            uiObject(s,"vectorBaud")->setProperty("value",0);
            activateCombo(s,"vectorMode",9);
            return QJsonObject{{"end_sample",qint64(end)},{"baud",v["baud"].toDouble()},
                {"evm_pct",v["evm"].toDouble()},{"offset_hz",v["offset"].toDouble()}};
        });
        add(100,"report a missing OQPSK symbol rate instead of waiting for more IQ",[](UiSmokeState& s) {
            const auto label=uiObject(s,"vectorState")->property("text").toString();
            require(s.controller->probeFrame()["state"].toInt()==6 && label.contains("OQPSK"),"Incorrect VSA status");
            s.controller->stop();
            return QJsonObject{{"message",label}};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-ofdm")) {
        auto temp=std::make_shared<QTemporaryDir>();
        add(90,"open a band-limited OFDM recording in the filtered IF",[temp](UiSmokeState& s) {
            auto& c=*s.controller;
            if (c.running()) c.stop();
            c.setMuted(true);
            std::mt19937 data(4800);
            std::vector<cf32> iq;
            constexpr int n=256,prefix=64;
            Fft fft(n);
            while (iq.size()<48000*6) {
                std::fill_n(fft.input(),n,cf32{});
                for (int k=-21;k<=21;++k) if (k && k!=13)
                    fft.input()[(n+k)%n]=cf32((data()&1) ? .02f : -.02f,(data()&1) ? .02f : -.02f);
                for (int k:{-21,-7,7,21}) fft.input()[(n+k)%n]=(k==21 ? -1.f : 1.f)*.02f*std::sqrt(2.f);
                const auto wave=fft.executePrepared();
                for (int i=-prefix;i<n;++i)
                    iq.push_back(std::conj(wave[(n+i)%n])*cf32(std::polar(1.,kTwoPi*(42.5+2*187.5)*iq.size()/48000.)));
            }
            const auto path=temp->filePath("ofdm.cf32");
            writeBytes(path,QByteArray::fromRawData(reinterpret_cast<const char*>(iq.data()),iq.size()*sizeof(cf32)));
            require(c.loadRawFile(QUrl::fromLocalFile(path),48000,90e6,"cf32_le"),"Missing test IQ");
            c.setActiveFrequency(90e6);
            c.setActiveMode(c.demodModes().indexOf("NFM"));
            c.setActiveBandwidth(16000);
            c.start();
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            auto* tool=uiWindow(s,"signalToolsDialog");
            tool->resize(1100,974);
            invokeUi(uiObject(s,"signalToolPage22"),"clicked");
            return QJsonObject{};
        });
        add(160,"drag the Signal Tools heading with the mouse without moving the receiver",[](UiSmokeState& s) {
            auto* tool=uiWindow(s,"signalToolsDialog");
            auto* header=qobject_cast<QQuickItem*>(uiObject(s,"signalToolDragArea"));
            require(header && header->isVisible() && header->width()>60,"Missing title drag region");
            const auto scene=header->mapToScene({42,header->height()/2});
            const auto parent=s.window->geometry(),before=tool->geometry();
            const QPoint delta(71,37);
            sendMouse(tool,QEvent::MouseButtonPress,scene);
            sendMouse(tool,QEvent::MouseMove,scene+delta);
            sendMouse(tool,QEvent::MouseButtonRelease,scene);
            const auto moved=tool->position()-before.topLeft();
            require((moved-delta).manhattanLength()<=2 && tool->size()==before.size() && s.window->geometry()==parent &&
                    tool->property("page").toInt()==22 && s.controller->running(),"Dragging did not move just the instrument window");
            return QJsonObject{{"dx",moved.x()},{"dy",moved.y()}};
        });
        add(850,"measure CP, recover the subcarrier grid and save its rows",[](UiSmokeState& s) {
            auto& c=*s.controller;
            require(pumpUntil([&]{return c.probeFrame()["useful"].toInt()==256;},2300),"OFDM grid did not synchronize");
            const auto f=c.probeFrame();
            require(f["prefix"].toInt()==64 && near(f["offset"].toDouble(),42.5,2) && near(f["symbolRate"].toDouble(),150,.01),
                    "Incorrect CP, CFO or clock");
            c.holdInstrument(true);
            require(uiWindow(s,"signalToolsDialog")->grabWindow().save(QDir(s.directory).filePath("ofdm.png")),"Missing OFDM plot");
            activateCombo(s,"ofdmSection",1);
            require(uiObject(s,"ofdmPilots")->setProperty("text","-21,-7,7,21:-1"),"Pilot input missing");
            activateCombo(s,"ofdmModulation",2);
            require(pumpUntil([&]{return c.probeFrame()["tracking"].toInt()==4;},2200),"Frozen pilot grid did not match");
            auto tracked=c.probeFrame();
            require(tracked["hold"].toBool() && tracked["integer"].toInt()==2 && near(tracked["totalHz"].toDouble(),417.5,2)
                && tracked["dataCount"].toInt()==37 && c.ofdmCarrier(1).contains("evm")
                && !c.ofdmCarrier(13).contains("evm") && c.ofdmCarrier(7)["kind"].toInt()==2,
                "Incorrect integer CFO, null or pilot mask");
            const auto csv=QDir(s.directory).filePath("grid.csv");
            require(c.exportInstrument(QUrl::fromLocalFile(csv)),"Cannot export OFDM");
            QFile file(csv);
            require(file.open(QFile::ReadOnly) && file.readAll().contains("carrier,0,13,2437.5,"),"Missing grid coordinates");
            return QJsonObject{{"offset_hz",f["offset"].toDouble()},{"spacing_hz",f["spacing"].toDouble()},
                {"integer_bins",tracked["integer"].toInt()},{"data_evm_pct",tracked["evm"].toDouble()},
                {"correlation",f["correlation"].toDouble()},{"symbols",f["symbols"].toInt()}};
        });
        add(170,"inspect the selected carrier and switch to the SCF of the held window",[](UiSmokeState& s) {
            auto& c=*s.controller;
            require(uiWindow(s,"signalToolsDialog")->grabWindow().save(QDir(s.directory).filePath("subcarriers.png")),"Missing carrier view");
            activateCombo(s,"ofdmSection",2);
            const auto scf=c.probeFrame()["scf"].toMap();
            require(scf["bins"].toInt()==128 && scf["frames"].toInt()==511 &&
                c.inspectScf(64,0)["msc"].toDouble()>.999 && c.inspectScf(0,20).isEmpty(),"Invalid SCF axes");
            const auto path=QDir(s.directory).filePath("surface.csv");
            require(c.exportScf(QUrl::fromLocalFile(path)),"Could not export SCF");
            return QJsonObject{{"frames",scf["frames"].toInt()},{"alpha_step",scf["alphaStep"].toDouble()},
                               {"rbw_hz",scf["rbw"].toDouble()}};
        });
        add(180,"capture the two-dimensional density surface",[](UiSmokeState& s) {
            const auto picture=captureScf(s,false);
            activateCombo(s,"scfMetric",1);
            activateCombo(s,"scfSlice",2);
            auto& c=*s.controller;
            const auto column=c.scfSlice(64,true,true),row=c.scfSlice(0,false,false);
            require(column.size()==256 && row.size()==256 && column[1].toDouble()>.999 &&
                    near(row[0].toDouble(),-24000.,.001) && c.scfSlice(128,true,true).isEmpty(),
                    "SCF slice coordinates or null mask invalid");
            return picture;
        });
        add(120,"carry the same 32768 complex IF samples to the VSA without reacquiring",[](UiSmokeState& s) {
            auto& c=*s.controller;
            const auto end=c.probeFrame()["endSample"].toULongLong();
            const auto picture=captureScf(s,true);
            invokeUi(uiObject(s,"signalToolPage20"),"clicked");
            require(pumpUntil([&]{return c.probeFrame().contains("state");},1600),"Shared IF did not reach the VSA");
            const auto f=c.probeFrame();
            require(f["hold"].toBool() && end>0 && f["endSample"].toULongLong()==end &&
                f["samples"].toInt()==32768 && f["state"].toInt()!=4,"VSA lost the held sample range or falsely locked");
            s.controller->stop();
            return QJsonObject{{"samples",f["samples"].toInt()},{"end_sample",qint64(end)},{"vsa_state",f["state"].toInt()},
                               {"image",picture}};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-coherent-pair")) {
        auto temp=std::make_shared<QTemporaryDir>();
        const auto analyzer=[](UiSmokeState& s) {
            auto* a=qobject_cast<PairAnalyzer*>(uiObject(s,"pairAnalysis"));
            require(a,"No paired-channel analyzer");
            return a;
        };
        add(80,"write two synthetic dual-RX snapshots and inspect the uncalibrated cross-spectrum",[temp,analyzer](UiSmokeState& s) {
            using Capture=CoherentCapture;
            constexpr double rate=2048000.,center=100.e6,tone=128000.;
            constexpr int delay=7;
            const auto gain=cf32(std::polar(.65,.46));
            const auto phase=cf32(std::polar(1.,-kTwoPi*(center+tone)*.75*.5/PairSpectrum::speed));
            std::minstd_rand random(7128);
            std::normal_distribution<float> noise(0,.004f);
            auto n=[&]{return cf32(noise(random),noise(random));};
            for (int signal=0;signal<2;++signal) {
                std::vector<cf32> a(Capture::length),b(Capture::length);
                for (int k=0;k<int(Capture::length);++k) {
                    if (!signal) {
                        a[k]=n()*40.f;
                        b[k]=k>=delay ? gain*a[k-delay]+n()*.05f : n();
                    } else {
                        a[k]=cf32(std::polar(.24,kTwoPi*tone*k/rate))+n();
                        b[k]=gain*(cf32(std::polar(.24,kTwoPi*tone*(k-delay)/rate))*phase+n());
                    }
                }
                Capture snapshot;
                snapshot.feed(a,b,rate,center,123456789);
                const auto error=snapshot.save(temp->filePath(signal ? "pair.sigmf-data" : "splitter.sigmf-data"),0,1,{});
                require(error.isEmpty(),error);
            }
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            uiWindow(s,"signalToolsDialog")->resize(1130,955);
            invokeUi(uiObject(s,"signalToolPage23"),"clicked");
            auto* view=uiObject(s,"pairView");
            view->setProperty("recording",QUrl::fromLocalFile(temp->filePath("pair.sigmf-meta")));
            invokeUi(view,"refresh");
            auto* a=analyzer(s);
            require(pumpUntil([&]{return !a->busy();}) && a->error().isEmpty() &&
                    a->result().contains("cross") && !a->result().contains("sum") &&
                    !a->result().contains("direction"),"Uncalibrated reading mismatch: "+a->error());
            return QJsonObject{};
        });
        add(100,"resolve the path imbalance and steer toward a 30-degree synthetic wave",[temp,analyzer](UiSmokeState& s) {
            auto* view=uiObject(s,"pairView");
            view->setProperty("splitter",QUrl::fromLocalFile(temp->filePath("splitter.sigmf-meta")));
            invokeUi(view,"refresh");
            auto* a=analyzer(s);
            require(pumpUntil([&]{return !a->busy();}) && a->error().isEmpty(),"Calibration failed: "+a->error());
            for (const auto& field:{"pairSpacing","pairAngle"}) {
                auto* control=uiObject(s,field);
                control->setProperty("value",QString(field)=="pairSpacing" ? 750 : 30);
                invokeUi(control,"valueModified");
            }
            activateCombo(s,"pairTrace",3);
            const auto r=a->result();
            require(r["lag"].toInt()==7 && near(r["gain"].toDouble(),20*std::log10(.65),.01) &&
                    near(r["phase"].toDouble(),.46*180/kPi,.01) && near(r["direction"].toDouble(),30,.1),
                    "Unexpected calibration or peak direction");
            const auto point=a->at(r["peak"].toInt());
            const auto rejection=point["sum"].toDouble()-point["difference"].toDouble();
            require(near(point["frequency"].toDouble(),100128000,.01) && point["msc"].toDouble()>.99 &&
                near(point["sum"].toDouble(),20*std::log10(.24),.02) && rejection>50,"Steering sign or amplitude mismatch");
            const auto csv=temp->filePath("beams.csv");
            require(a->exportCsv(QUrl::fromLocalFile(csv)),"Cannot export paired power curves");
            QFile file(csv);
            require(file.open(QFile::ReadOnly) && file.readLine().contains("difference_dbfs") &&
                file.readAll().count('\n')==1024,"Missing bins in paired spectrum file");
            return QJsonObject{{"direction_deg",r["direction"].toDouble()},{"path_gain_db",r["gain"].toDouble()},
                {"path_phase_deg",r["phase"].toDouble()},{"lag_samples",r["lag"].toInt()},{"sum_minus_difference_db",rejection}};
        });
        add(150,"hide spatial aliases and reject a narrow tone used as calibration",[temp,analyzer](UiSmokeState& s) {
            require(uiWindow(s,"signalToolsDialog")->grabWindow().save(QDir(s.directory).filePath("pair.png")),
                    "Missing coherent pair plot");
            auto* a=analyzer(s);
            a->steer(2000,30);
            require(!a->result().contains("direction") && !a->result().contains("sum"),"Spatial alias reported as direction");
            a->load(QUrl::fromLocalFile(temp->filePath("splitter.sigmf-meta")),QUrl::fromLocalFile(temp->filePath("pair.sigmf-meta")));
            require(pumpUntil([&]{return !a->busy();}) && !a->error().isEmpty() && a->result().isEmpty(),
                    "Ambiguous narrow calibration accepted");
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-event-archive")) {
        const auto monitor=[](UiSmokeState& s){return qobject_cast<SpectrumMonitor*>(s.controller->spectrumMonitor());};
        const auto rows=std::make_shared<QSet<qint64>>();
        add(90,"create 260 events in a local capture and open the time-frequency history",[monitor](UiSmokeState& s) {
            auto* m=monitor(s);
            require(m->start(8,2,5,1,10),"Could not arm the archive");
            SpectrumFrame f;
            f.fftSize=1024;
            f.sampleRate=1024000;
            f.centerFrequency=101e6;
            f.gapBefore=true;
            f.rawDb.assign(1024,-98.f);
            for (int i=0;i<26;++i) {
                std::fill(f.rawDb.begin(),f.rawDb.end(),-98.f);
                f.sampleStart=1024*i;f.sampleEnd=f.sampleStart+1024;
                for (int k=0;k<10;++k) f.rawDb[50+k*100+i%4]=-82.f+(i*7+k)%28;
                m->observe(f);
            }
            m->stop();
            require(pumpUntil([&]{return !m->busy();}) && m->error().isEmpty(),"Event write failed: "+m->error());
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            uiWindow(s,"signalToolsDialog")->resize(1120,878);
            invokeUi(uiObject(s,"signalToolPage21"),"clicked");
            uiObject(s,"spectrumEventsView")->setProperty("historyMode",true);
            const auto date=QDateTime::currentDateTimeUtc().date();
            require(m->searchUtc(101e6,1024000,date.toString(Qt::ISODate),date.addDays(1).toString(Qt::ISODate)),
                    "UTC query failed");
            return QJsonObject{};
        });
        add(250,"page past tied detection timestamps and retain stable row identities",[monitor,rows](UiSmokeState& s) {
            auto* m=monitor(s);
            require(!m->busy() && m->more() && m->history().size()==250 && m->page()==1,
                    "First page incomplete: "+m->error());
            for (const auto& e:m->history()) rows->insert(e.toMap()["row"].toLongLong());
            invokeUi(uiObject(s,"eventsOlder"),"clicked");
            require(pumpUntil([&]{return !m->busy();}) && m->history().size()==10 && m->page()==2 && !m->more(),
                    "Unexpected last page");
            for (const auto& e:m->history()) rows->insert(e.toMap()["row"].toLongLong());
            require(rows->size()==260,"Tied-event pagination duplicated rows");
            invokeUi(uiObject(s,"eventsNewer"),"clicked");
            require(pumpUntil([&]{return !m->busy();}) && m->page()==1 && m->more(),"Missing previous page");
            return QJsonObject{{"unique_events",rows->size()}};
        });
        add(120,"filter by frequency and reject reversed UTC intervals",[monitor](UiSmokeState& s) {
            auto* m=monitor(s);
            require(uiWindow(s,"signalToolsDialog")->grabWindow().save(QDir(s.directory).filePath("timeline.png")),
                    "Missing event history image");
            require(!m->searchUtc(101e6,1000,"2025-04-06","2025-04-05"),"Invalid date order accepted");
            require(m->searchUtc(101039500,4000,"2020-01-01 00:00:00","") &&
                    pumpUntil([&]{return !m->busy();}) && m->history().size()==26,"Narrow frequency query failed");
            return QJsonObject{{"filtered_events",m->history().size()}};
        });
        add(180,"schedule a follow-up from the filtered CFAR row and preserve its evidence",[monitor](UiSmokeState& s) {
            auto* m=monitor(s);
            const auto event=m->history().first().toMap();
            auto* g=static_cast<GeoService*>(s.controller->geo());
            const auto key=event["eventKey"].toString();
            require(!key.isEmpty() && m->observation(key).value("spectrumEvent")==event &&
                    m->observation("unavailable").isEmpty(),"CFAR selection did not resolve a stable ID");
            require(s.controller->setRecordingDirectory(QUrl::fromLocalFile(QDir(s.directory).absoluteFilePath("follow-up"))),
                    "Could not isolate the observation folder");
            invokeUi(uiObject(s,"cfarPlan0"),"clicked");
            require(uiObject(s,"geoWorkspace")->property("page").toInt()==5 &&
                    uiObject(s,"missionCenter")->property("section").toInt()==1 &&
                    std::abs(uiObject(s,"missionHz")->property("text").toDouble()-event["frequency"].toDouble())<1,
                    "The plan did not inherit the selected peak");
            uiObject(s,"missionStart")->setProperty("text",QDateTime::currentDateTimeUtc().addSecs(60).toString(Qt::ISODateWithMs));
            invokeUi(uiObject(s,"missionEnqueue"),"clicked");
            require(g->queue().size()==1,"Could not queue the follow-up: "+g->status());
            const auto job=g->queue().first().toMap();
            require(job["kind"]=="cfar" && job["targetId"]==key && job["spectrumEvent"].toMap()["hits"]==event["hits"],
                    "Filtered event identity or evidence changed");
            auto image=capture(s,"cfar-plan.png",s.window->width(),s.window->height(),false);
            require(g->cancelMission(job["id"].toString()) && pumpUntil([&]{return g->finalizing()==0;}) &&
                    g->report(job["id"].toString())["spectrumEvent"].toMap()["eventKey"]==key,"Missing provenance in the archived report");
            return image;
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-reference-vsa")) {
        auto temp=std::make_shared<QTemporaryDir>();
        add(85,"open the vector tool with a clean 8PSK test signal",[temp](UiSmokeState& s) {
            std::mt19937 random(9071);
            std::vector<cf32> samples(48000*5);
            cf32 symbol{};
            for (std::size_t i=0;i<samples.size();++i) {
                if (i%12==0) symbol=cf32(std::polar(.3,kTwoPi*(random()%8)/8));
                samples[i]=symbol*cf32(std::polar(1.,kTwoPi*90.25*i/48000.));
            }
            const auto path=temp->filePath("psk8.cf32");
            writeBytes(path,QByteArray::fromRawData(reinterpret_cast<const char*>(samples.data()),samples.size()*sizeof(cf32)));
            auto& c=*s.controller;
            c.setMuted(true);
            require(c.loadRawFile(QUrl::fromLocalFile(path),48000,100e6,"cf32_le"),"Cannot open 8PSK fixture");
            c.setActiveFrequency(100e6);
            c.setActiveMode(c.demodModes().indexOf("NFM"));
            c.setActiveBandwidth(16000);
            c.start();
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            uiWindow(s,"signalToolsDialog")->resize(1130,1080);
            invokeUi(uiObject(s,"signalToolPage20"),"clicked");
            activateCombo(s,"vectorMode",3);
            return QJsonObject{};
        });
        add(650,"match a known preamble and measure an intentional error outside it",[](UiSmokeState& s) {
            auto& c=*s.controller;
            require(pumpUntil([&]{return c.probeFrame()["state"].toInt()==4;},2200),"No 8PSK lock");
            c.holdInstrument(true);
            const auto frame=c.probeFrame();
            require(frame.contains("iqGain") && frame.contains("iqSkew") && frame["trend"].toList().size()>=7*256,
                    "Missing VSA diagnostics");
            require(c.exportInstrument(QUrl::fromLocalFile(QDir(s.directory).filePath("vsa.csv"))),"Missing VSA timeline");
            const auto bits=c.probeFrame()["bits"].toString();
            require(bits.size()>3*300,"Short capture");
            auto known=bits.mid(3*27,3*(64+192));
            known[3*108]=known[3*108]=='0' ? '1' : '0';
            auto* comparison=uiObject(s,"vectorCompare");
            require(comparison->setProperty("known",known),"Missing reference input");
            auto* button=findUiObject(comparison,"alignVectorBits");
            require(button && button->property("enabled").toBool(),"Cannot select reference matching");
            invokeUi(button,"clicked");
            const auto m=comparison->property("result");
            const auto r=m.metaType()==QMetaType::fromType<QJSValue>() ? m.value<QJSValue>().toVariant().toMap() : m.toMap();
            require(r["start"].toInt()==27 && r["errors"].toInt()==1 && r["bits"].toInt()==576 &&
                r["frames"].toInt()==4 && r["failed"].toInt()==1,"Reference or frame match failed");
            return QJsonObject::fromVariantMap(r);
        });
        add(130,"discard stale reference metrics after an edit",[](UiSmokeState& s) {
            auto* comparison=uiObject(s,"vectorCompare");
            require(uiWindow(s,"signalToolsDialog")->grabWindow().save(QDir(s.directory).filePath("reference.png")),
                    "Missing reference comparison image");
            comparison->setProperty("known","1101");
            const auto m=comparison->property("result");
            const auto r=m.metaType()==QMetaType::fromType<QJSValue>() ? m.value<QJSValue>().toVariant().toMap() : m.toMap();
            require(!r.contains("bits"),"Reference metrics outlived the input");
            s.controller->stop();
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-instruments")) {
        const auto grab=[](UiSmokeState& s,const QString& name) {
            auto* tool=uiWindow(s,"signalToolsDialog");
            require(tool->grabWindow().save(QDir(s.directory).filePath(name+".png")),"Cannot capture signal tool");
        };
        add(80,"open independent signal window on a QPSK file with an adjacent carrier",[](UiSmokeState& s){
            auto& c=*s.controller;
            std::mt19937 rng(231);
            std::normal_distribution<float> noise(0,.005f);
            std::vector<cf32> iq(48000*10);
            cf32 symbol{};
            for (std::size_t n=0;n<iq.size();++n) {
                if (n%8==0) symbol={rng()%2 ? .24f : -.24f,rng()%2 ? .24f : -.24f};
                iq[n]=symbol*cf32(std::polar(1.,kTwoPi*105.75*n/48000.))+
                    cf32(std::polar(.25,kTwoPi*15120.23*n/48000.))+cf32(noise(rng),noise(rng));
            }
            const auto path=QDir(s.directory).filePath("vector.cf32");
            writeBytes(path,QByteArray::fromRawData(reinterpret_cast<const char*>(iq.data()),iq.size()*sizeof(cf32)));
            c.setMuted(true);
            require(c.loadRawFile(QUrl::fromLocalFile(path),48000,100e6,"cf32_le"),"Cannot load IQ file");
            c.setActiveFrequency(100e6);
            c.setActiveMode(c.demodModes().indexOf("NFM"));
            c.setActiveBandwidth(12500);
            c.start();
            const auto original=s.window->geometry();
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            auto* t=uiWindow(s,"signalToolsDialog");
            require(t->isTopLevel() && !t->transientParent() && t->modality()==Qt::NonModal &&
                !(t->flags()&Qt::FramelessWindowHint),"Signal window is embedded or modal");
            t->resize(1120,980);
            const auto position=t->position()+QPoint(17,22);
            t->setPosition(position);
            invokeUi(uiObject(s,"signalToolPage20"),"clicked");
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            require(t->position()==position && t->size()==QSize(1120,980) && s.window->geometry()==original &&
                uiWindow(s,"signalToolsDialog")==t && t->property("page").toInt()==20,"Reopen lost the detached window");
            return QJsonObject{};
        });
        add(850,"inspect synchronized VFO symbols and export the frozen decision table",[grab](UiSmokeState& s){
            auto& c=*s.controller;
            require(pumpUntil([&]{return c.probeFrame().value("state").toInt()==4;},1700),
                QString("VSA did not lock (state %1)").arg(c.probeFrame().value("state").toInt()));
            const auto f=c.probeFrame();
            require(f.value("mode").toInt()==2 && std::abs(f.value("baud").toDouble()-6000)<2 &&
                std::abs(f.value("offset").toDouble()-105.75)<2,"Unexpected modulation or carrier");
            grab(s,"constellation");
            c.holdInstrument(true);
            require(c.exportInstrument(QUrl::fromLocalFile(QDir(s.directory).filePath("symbols.csv"))),"Missing symbol CSV");
            const auto end=f.value("endSample").toULongLong();
            invokeUi(uiObject(s,"signalToolPage22"),"clicked");
            require(pumpUntil([&]{return c.probeFrame()["scf"].toMap().contains("bins");},1800),
                    "VSA window did not reach the cyclic spectrum");
            const auto ofdm=c.probeFrame();
            require(end>0 && ofdm["endSample"].toULongLong()==end && ofdm["samples"].toInt()==16384 &&
                    ofdm["hold"].toBool() && !ofdm["useful"].toInt(),"Changed IF range or false prefix lock on QPSK");
            activateCombo(s,"ofdmSection",2);
            return QJsonObject{{"baud",f.value("baud").toDouble()},{"evm",f.value("evm").toDouble()},
                {"mer",f.value("mer").toDouble()},{"offset",f.value("offset").toDouble()},
                {"samples",ofdm["samples"].toInt()},{"end_sample",qint64(end)}};
        });
        add(160,"check the rendered SCF of the QPSK window before changing layers",[](UiSmokeState& s){
            const auto picture=captureScf(s,false);
            activateCombo(s,"scfMetric",1);
            activateCombo(s,"scfSlice",2);
            return picture;
        });
        add(180,"compare the frozen MSC heatmap against the expected screen pixels",[](UiSmokeState& s){
            const auto picture=captureScf(s,true);
            invokeUi(uiObject(s,"signalToolPage19"),"clicked");
            auto* offset=uiObject(s,"zoomOffset");
            offset->setProperty("value",15120);
            invokeUi(offset,"valueModified");
            return picture;
        });
        add(860,"inspect independent zoom window alongside the overview",[grab](UiSmokeState& s){
            auto& c=*s.controller;
            require(pumpUntil([&]{return c.probeFrame().contains("zoom");},1500),"Zoom never filled");
            auto z=c.probeFrame().value("zoom").toMap();
            const auto rbw=c.probeFrame()["rbw"].toDouble();
            require(std::abs(z.value("peakHz").toDouble()-15120.23)<.2 && rbw>0 && rbw<=5,
                "Incorrect Zoom frequency or bandwidth");
            grab(s,"zoom");
            require(c.exportInstrument(QUrl::fromLocalFile(QDir(s.directory).filePath("zoom.csv"))),"Missing zoom CSV");
            invokeUi(uiObject(s,"signalToolPage21"),"clicked");
            invokeUi(uiObject(s,"spectrumEventSwitch"),"clicked");
            return QJsonObject{{"peak",z["peakHz"].toDouble()},{"rbw",rbw}};
        });
        add(970,"close the window without interrupting reception or armed monitoring",[grab](UiSmokeState& s){
            auto* monitor=qobject_cast<SpectrumMonitor*>(s.controller->spectrumMonitor());
            require(monitor && monitor->enabled() && !monitor->activeEvents().isEmpty(),"Missing active CFAR event");
            grab(s,"events");
            uiWindow(s,"signalToolsDialog")->close();
            require(s.controller->running() && monitor->enabled(),"Closing tools stopped a background job");
            s.controller->stop();
            require(!monitor->enabled(),"Monitoring continued with no source");
            return QJsonObject{};
        });
        add(250,"query the recorded adjacent carrier using a frequency and time range",[](UiSmokeState& s){
            auto* monitor=qobject_cast<SpectrumMonitor*>(s.controller->spectrumMonitor());
            monitor->search(100015120,200,1);
            require(pumpUntil([&]{return !monitor->busy();}) && monitor->error().isEmpty() &&
                !monitor->history().isEmpty(),"Missing local event database rows");
            require(monitor->exportCsv(QUrl::fromLocalFile(QDir(s.directory).filePath("events.csv"))),"Event CSV failed");
            return QJsonObject{{"rows",monitor->history().size()}};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-analysis")) {
        const auto grab=[](UiSmokeState& s,const QString& name) {
            auto* tool=qobject_cast<QQuickWindow*>(findUiObject(s.window.data(),"signalToolsDialog"));
            auto* window=tool && tool->isVisible() ? tool : s.window.data();
            require(window->grabWindow().save(QDir(s.directory).filePath(name+".png")),"Cannot capture analysis UI");
        };
        add(120,"cancel a stale layer and apply the latest local band plan",[](UiSmokeState& s) {
            auto& c=*s.controller;
            s.window->resize(1280,820);
            c.setMuted(true);c.start();
            QTemporaryDir fixtures;require(fixtures.isValid(),"No temp folder");
            EarthSurface earth;
            const auto file=fixtures.filePath("test.png");
            QImage image(128,64,QImage::Format_RGB32);image.fill(Qt::cyan);
            require(image.save(file),"No map image");
            const auto url=QUrl::fromLocalFile(file);
            earth.requestCloud(url,-180,-90,180,90);
            earth.clearCloud();
            require(!earth.loading() && !earth.cloudLoaded(),"Cancelled layer kept working");
            earth.requestCloud(QUrl::fromLocalFile(fixtures.filePath("missing")),0,0,1,1);
            earth.requestCloud(url,100,10,130,20);
            require(pumpUntil([&]{return !earth.loading() && earth.cloudLoaded();}),"Valid layer did not replace stale request");
            const auto bands=fixtures.filePath("bands.json");
            writeBytes(bands,R"({"format":"SDRX band plan","version":1,"bands":[{"start":100020000,"end":100030000,"name":"Bench band","mode":"NFM","bandwidth":12500,"step":12500}]})");
            require(c.requestBandTransfer(QUrl::fromLocalFile(bands),true) &&
                pumpUntil([&]{return !c.bandTransferActive();}) && c.bandCount()==1,"Band plan job failed");
            const auto out=fixtures.filePath("output.json");
            require(c.requestBandTransfer(QUrl::fromLocalFile(out),false) &&
                pumpUntil([&]{return !c.bandTransferActive();}) && QFile::exists(out),"Band export missing");
            c.clearBandPlan();
            invokeUi(uiObject(s,"diagnosticsDrawer"),"open");
            uiObject(s,"diagnosticContent")->setProperty("page",1);
            return QJsonObject{};
        });
        add(300,"inspect receiver and masked sample clock",[grab](UiSmokeState& s){
            require(uiObject(s,"receiverCheck")->property("visible").toBool(),"Device check page hidden");
            require(pumpUntil([&]{return s.controller->receiverCheck().contains("lastBlockUtc");}),"No live clock");
            grab(s,"device-check");
            uiObject(s,"diagnosticContent")->setProperty("page",2);
            return QJsonObject{};
        });
        add(200,"inspect installed plugins",[grab](UiSmokeState& s) {
            require(uiObject(s,"pluginList")->property("visible").toBool(),"Plugin list hidden");
            grab(s,"plugins");
            invokeUi(uiObject(s,"diagnosticsDrawer"),"close");
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            auto* tools=uiWindow(s,"signalToolsDialog");
            require(tools!=s.window && tools->isTopLevel() && !tools->transientParent() &&
                    tools->modality()==Qt::NonModal && !(tools->flags() & Qt::FramelessWindowHint),
                    "Signal Tools needs an independent framed desktop window");
            const auto receiver=s.window->geometry(), before=tools->geometry();
            tools->setPosition(before.topLeft()+QPoint(23,14));
            tools->resize(before.size()+QSize(38,25));
            invokeUi(uiObject(s,"signalToolPage17"),"clicked");
            const auto moved=tools->geometry();
            invokeUi(uiObject(s,"openSignalTools"),"triggered");
            require(moved.topLeft()!=before.topLeft() && moved.size()!=before.size() && s.window->geometry()==receiver &&
                    uiWindow(s,"signalToolsDialog")==tools && tools->geometry()==moved && tools->property("page").toInt()==17,
                    "Moving or re-opening Signal Tools changed the receiver or lost the current page");
            return QJsonObject{};
        });
        add(750,"spectrum density receives raw FFT windows",[grab](UiSmokeState& s) {
            auto page=uiObject(s,"spectrumDensityView");
            require(pumpUntil([&]{return page->property("ready").toBool();}),"Empty spectrum density");
            grab(s,"density");
            invokeUi(uiObject(s,"signalToolPage18"),"clicked");
            require(s.controller->armTrigger(0,2,-160,0,1000,true),"Demo IQ trigger could not arm");
            return QJsonObject{};
        });
        add(1150,"aligned trigger tracks share a cursor and survive changing language",[grab](UiSmokeState& s) {
            auto& c=*s.controller;
            const auto f=c.triggerView(2./7,1);
            require(!f["armed"].toBool() && f["number"].toULongLong()==1 && f["points"].toList().size()==1536 &&
                f["marker"]==f["sample"],"Missing IQ trigger or cursor not aligned");
            grab(s,"trigger");
            c.setSetting("display.language","en");
            return QJsonObject{{"sample",f["marker"].toString()}};
        });
        add(250,"English IQ controls",[grab](UiSmokeState& s) {
            grab(s,"trigger-en");
            invokeUi(uiObject(s,"signalToolPage17"),"clicked");
            return QJsonObject{};
        });
        add(750,"English density controls",[grab](UiSmokeState& s) {
            grab(s,"density-en");
            invokeUi(uiObject(s,"signalToolsDialog"),"close");
            return QJsonObject{};
        });
        scheduleNext(state);return;
    }
    if (QCoreApplication::arguments().contains("--verify-waterfall")) {
        add(200,"rendered waterfall rows keep sample time, pause markers and the historical peak",[](UiSmokeState& s) {
            auto* plot=qobject_cast<SpectrumItem*>(uiObject(s,"receiverSpectrum"));
            require(plot && plot->parentItem() && plot->parentItem()->parentItem(),"No spectrum item");
            auto* card=plot->parentItem()->parentItem();
            auto& c=*s.controller;
            c.stop();
            c.setWaterfallRate(30);
            pumpFor(120); // Drain auto-started demo frames before injecting test windows.
            plot->clearHistory();
            auto push=[&](std::uint64_t sequence,std::uint64_t start,int bin,unsigned revision) {
                auto f=std::make_shared<SpectrumFrame>();
                f->fftSize=1024; f->sampleRate=1024000;
                f->db.assign(f->fftSize,-110.f); f->db[bin]=-15.f;
                f->peakDb=-15; f->peakBin=bin; f->centerFrequency=100e6;
                f->sequence=sequence; f->sampleStart=start; f->sampleEnd=start+f->fftSize;
                f->rfRevision=revision; f->timeEpoch=revision;
                f->gapBefore=f->timingUnknown=f->resetPeaks=revision==2;
                plot->pushFrame(std::move(f));
            };
            push(1,0,510,1);
            push(2,4194304,519,1);
            constexpr double other=122./kWaterfallRows;
            const auto ready=pumpUntil([&]{return plot->waterfallRow(other)["valid"].toBool();},2400);
            require(ready,QString("Renderer did not publish the expected rows (API %1, revision %2, latest %3, rate %4)")
                    .arg(int(s.window->rendererInterface()->graphicsApi())).arg(plot->rowRevision())
                    .arg(plot->waterfallRow(0)["end"].toULongLong()).arg(plot->waterfallRate()));
            require(plot->waterfallRow(1./kWaterfallRows)["repeat"].toBool() && plot->rowDelta(0,1./kWaterfallRows)==0 &&
                    near(plot->rowDelta(0,other),4.096,1.e-8),"Displayed texture row clock mismatch");
            c.setWaterfallPaused(true);
            plot->stepReview(1);
            require(near(plot->peakOffset(),-2000),"Paused peak is not the selected historical peak");
            card->setProperty("measureMarkers",true); card->setProperty("markerRowA",0.);
            card->setProperty("markerRowB",other);
            const auto label=card->property("markerTime").toString();
            require(label.contains("4096.000"),"QML readout did not use sample clocks");
            c.setWaterfallPaused(false); c.setWaterfallRate(0);
            push(3,5200000,528,2);
            require(pumpUntil([&]{return plot->waterfallRow(0)["gap"].toBool();}),"Missing gap row");
            require(plot->waterfallRow(1./kWaterfallRows)["valid"].toBool() &&
                    !std::isfinite(plot->rowDelta(0,1./kWaterfallRows)),"Rate change lost history or bridged a gap");
            return QJsonObject{{"marker",label},{"rows_between",122},{"zero_on_repeat",true},{"gap_unknown",true}};
        });
        scheduleNext(state); return;
    }
    if (QCoreApplication::arguments().contains("--verify-receiver-settings")) {
        add(0, "open interface settings at 150 percent in the minimum window", [](UiSmokeState& s) {
            s.window->resize(1080, 720);
            s.controller->setSetting("display.ui_scale", 1.5);
            invokeUi(uiObject(s, "settingsDialog"), "open");
            return QJsonObject{};
        });
        add(100, "click the font arrow, drag the scrollbar and select a visible font", [](UiSmokeState& s) {
            auto* picker = qobject_cast<QQuickItem*>(uiObject(s, "uiFontSetting"));
            auto* popup = picker->property("popup").value<QObject*>();
            clickPoint(picker, {picker->width() - 12, picker->height() / 2});
            require(pumpUntil([&] { return popup->property("opened").toBool(); }), "Font arrow did not open the list");
            auto* list = popup->property("contentItem").value<QQuickItem*>();
            auto* bar = qobject_cast<QQuickItem*>(uiObject(s, "uiFontSettingScrollBar"));
            auto* thumb = bar->property("contentItem").value<QQuickItem*>();
            require(list && thumb && bar->isVisible() && list->property("contentHeight").toReal() > list->height(),
                    "Long font list lacks a usable scrollbar");
            auto point = thumb->mapToScene(thumb->boundingRect().center());
            auto* eventWindow = bar->window();
            require(eventWindow, "Scrollbar is detached from the popup window");
            sendMouse(eventWindow, QEvent::MouseButtonPress, point);
            const bool grabbed = bar->property("pressed").toBool();
            point = bar->mapToScene({bar->width() / 2, bar->height() - 2});
            sendMouse(eventWindow, QEvent::MouseMove, point);
            pumpFor(40);
            sendMouse(eventWindow, QEvent::MouseButtonRelease, point);
            require(grabbed && pumpUntil([&] { return list->property("atYEnd").toBool(); }),
                    "Dragging the scrollbar did not reach the end of the font list");
            eventWindow->grabWindow().save(QDir(s.directory).filePath("font-list.png"));
            const auto local = list->boundingRect().center();
            auto* items = list->property("contentItem").value<QQuickItem*>();
            const auto hit = items->mapFromItem(list, local);
            auto* row = items->childAt(hit.x(), hit.y());
            require(row && row->property("index").toInt() > 0, "No visible font at click position");
            const auto name = row->property("text").toString();
            clickPoint(list, local);
            require(pumpUntil([&] { return !popup->property("visible").toBool() && s.controller->uiFontFamily() == name; }),
                    "Click on a scrolled font row did not select that font");
            s.controller->setSetting("display.font_family", "");
            return QJsonObject{{"font", name}};
        });
        for (bool docked : {false, true}) {
            for (int projection : {0, 1, 2}) {
                add(75, "check map projections in the explorer and dock", [docked,projection](UiSmokeState& s) {
                    if (projection == 0) {
                        if (docked) invokeUi(uiObject(s, "geoWorkspace"), "dockRequested");
                        else {
                            invokeUi(uiObject(s, "uiFontSetting")->property("popup").value<QObject*>(), "close");
                            invokeUi(uiObject(s,"settingsDialog"),"close");
                            invokeUi(uiObject(s,"featuresButton"),"clicked");
                        }
                    }
                    auto* map = uiObject(s, "stationMap");
                    QMetaObject::invokeMethod(map, "changeProjection", Q_ARG(QVariant, QVariant(projection)));
                    pumpFor(60);
                    auto* frame=qobject_cast<QQuickItem*>(uiObject(s,projection==2?"stationSky":"mapGestures"));
                    require(frame && frame->isVisible() && frame->height()>80 && frame->window()==s.window,
                            "Map outside the workspace");
                    require(map->property("docked").toBool()==docked,"Wrong map host");
                    if(projection==2) s.window->grabWindow().save(QDir(s.directory).filePath(docked?"sky-docked.png":"sky-explorer.png"));
                    return QJsonObject{{"docked",docked},{"projection", projection}};
                });
            }
        }
        add(60, "read frequency labels and scroll the toolbar beside the docked map", [](UiSmokeState& s) {
            auto* ruler = qobject_cast<QQuickItem*>(uiObject(s, "frequencyRuler"));
            QList<QRectF> ticks;
            for (auto* item : ruler->childItems()) {
                if (item->objectName() == "frequencyTick") ticks.append(item->mapRectToItem(ruler, item->boundingRect()));
            }
            require(!ticks.isEmpty(), "The docked spectrum lost its frequency scale");
            std::sort(ticks.begin(), ticks.end(), [](const QRectF& a, const QRectF& b) { return a.left() < b.left(); });
            double right = -1;
            for (const auto& tick : ticks) {
                require(tick.left() >= 0 && tick.left() > right && tick.right() <= ruler->width() + 1,
                        "Docked frequency labels overlap or extend outside the scale");
                right = tick.right();
            }
            auto* viewport = qobject_cast<QQuickItem*>(uiObject(s, "spectrumToolbarViewport"));
            auto* bar = qobject_cast<QQuickItem*>(uiObject(s, "spectrumToolbarScrollBar"));
            auto* thumb = bar->property("contentItem").value<QQuickItem*>();
            require(viewport->clip() && bar->isVisible() && thumb, "Narrow spectrum toolbar cannot scroll");
            const auto start = thumb->mapToScene(thumb->boundingRect().center());
            const auto end = bar->mapToScene({bar->width() - 1, bar->height() / 2});
            sendMouse(bar->window(), QEvent::MouseButtonPress, start);
            sendMouse(bar->window(), QEvent::MouseMove, end);
            sendMouse(bar->window(), QEvent::MouseButtonRelease, end);
            require(pumpUntil([&] { return viewport->property("atXEnd").toBool(); }), "Toolbar scrollbar did not reach its last buttons");
            auto* fill = qobject_cast<QQuickItem*>(uiObject(s, "spectrumFillButton"));
            const auto center = fill->boundingRect().center();
            require(viewport->contains(fill->mapToItem(viewport, center)), "Spectrum fill button is outside the docked toolbar");
            const bool initial = s.controller->settings()["display.color_trace"].toBool();
            clickPoint(fill, center);
            require(s.controller->settings()["display.color_trace"].toBool() != initial, "Scrolled toolbar button did not receive the click");
            clickPoint(fill, center);
            viewport->setProperty("contentX", 0.0);
            uiObject(s, "mainMapDock")->setProperty("pinned", false);
            return QJsonObject{{"frequency_labels", ticks.size()}};
        });
        add(100, "open Signal Tools from More and switch to IF processing", [](UiSmokeState& s) {
            s.controller->setSetting("display.ui_scale", 1.0);
            invokeUi(uiObject(s, "settingsDialog"), "close");
            pumpFor(60);
            auto* more = qobject_cast<QQuickItem*>(uiObject(s, "moreButton"));
            clickPoint(more, more->boundingRect().center());
            auto* entry = qobject_cast<QQuickItem*>(uiObject(s, "openSignalTools"));
            require(pumpUntil([&] { return entry->isVisible(); }), "More did not show Signal Tools");
            clickPoint(entry, entry->boundingRect().center());
            auto* tools = uiObject(s, "signalToolsDialog");
            require(tools->property("visible").toBool(), "Signal Tools did not open");
            auto* notch = qobject_cast<QQuickItem*>(uiObject(s, "signalToolPage6"));
            clickPoint(notch, notch->boundingRect().center());
            require(tools->property("page").toInt() == 6, "IF processing is unreachable from Signal Tools");
            auto& c = *s.controller;
            invokeUi(uiObject(s,"addIfNotch"),"clicked");
            auto* update = uiObject(s,"updateIfNotch");
            require(update->property("enabled").toBool() && c.addVfo()==1,"Unable to select an A notch or create B");
            require(c.editIfNotch(-1,2500,200,40) && !update->property("enabled").toBool()
                    && !uiObject(s,"removeIfNotch")->property("enabled").toBool(), "B inherited A's notch selection");
            c.setAnalysisInput(0);
            require(uiObject(s,"probeInputLabel")->property("text").toString().contains("VFO B"),
                    "Cross-VFO operation target was omitted");
            invokeUi(update, "clicked");
            require(near(c.ifOptions()["notches"].toList().first().toMap()["offset"].toDouble(),2500),"A edited B's notch");
            c.clearIfNotches();
            require(c.removeVfo(1),"Cannot restore single VFO");
            c.clearIfNotches();
            invokeUi(tools, "close");
            return QJsonObject{};
        });
        add(80, "recording choices follow the actual VFOs, including removed slots", [](UiSmokeState& s) {
            auto* settings = uiObject(s, "settingsDialog");
            settings->setProperty("pageIndex", 3);
            invokeUi(settings, "open");
            auto* picker = uiObject(s, "recordingRouteSelector");
            auto choices = [&] { return picker->property("count").toInt(); };
            auto& c = *s.controller;
            require(choices() == 1 && picker->property("displayText") == "VFO A", "New profile offers phantom recording routes");
            require(c.addVfo() == 1 && choices() == 3 && c.setSetting("recording.audio_route", "B"), "B was not selectable after adding it");
            require(c.addVfo() == 2 && choices() == 4 && c.setSetting("recording.on_squelch", true) && choices() == 3, "Gated routing offered mix");
            require(c.removeVfo(1) && choices() == 2 && picker->property("displayText") == "VFO A", "Deleted B survived in the routing menu");
            require(c.setSetting("recording.audio_route", "C") && c.removeVfo(2) && choices() == 1 && c.settings()["recording.audio_route"] == "A", "Deleting C left an invalid gated route");
            c.setSetting("recording.on_squelch", false);
            c.toggleAudioRecording();
            const QString wave = c.recordingStatus();
            require(c.recordingAudio() && pumpUntil([&] { return QFileInfo(wave).size() > 8192; }), "VFO A did not write audio samples");
            c.toggleAudioRecording();
            const auto metadata = QJsonDocument::fromJson(readBytes(wave + ".json")).object();
            require(metadata["audio_route"] == "A", "Recorded WAV metadata disagrees with the selected VFO");
            invokeUi(settings, "close");
            s.window->resize(1440, 900);
            return QJsonObject{};
        });
        auto checkChoice = [](UiSmokeState& s, const char* name, const QString& expected) {
            auto* choice = uiObject(s, name);
            const auto text = choice->property("displayText").toString();
            const auto* content = qobject_cast<QQuickItem*>(choice->property("contentItem").value<QObject*>());
            require(text == expected, QStringLiteral("Incorrect translation on %1: %2").arg(name, text));
            require(content && content->isVisible(), QStringLiteral("Choice is hidden: %1").arg(name));
            const auto needed = QFontMetricsF(choice->property("font").value<QFont>()).horizontalAdvance(text);
            const auto available = content->width() - content->property("leftPadding").toDouble() - content->property("rightPadding").toDouble();
            require(available + 1 >= needed, QStringLiteral("Elided %1 in %2 (%3 px, needs %4)").arg(text, name).arg(available).arg(needed));
        };
        for (bool english : {false, true}) for (double scale : {1., 1.5}) {
            add(30, "select language and open the satellite controls", [english,scale](UiSmokeState& s) {
                auto* dialog = uiObject(s,"settingsDialog"); dialog->setProperty("pageIndex",0); invokeUi(dialog,"open");
                activateCombo(s, "languageSetting", english ? 1 : 0);
                s.controller->setSetting("display.ui_scale", scale);
                require(s.controller->uiLanguage() == (english ? "en" : "zh_CN"), "Language setting was not applied");
                invokeUi(dialog,"close");
                auto* workspace=uiObject(s,"geoWorkspace");
                if (!workspace->property("visible").toBool()) invokeUi(uiObject(s,"featuresButton"),"clicked");
                invokeUi(uiObject(s,"geoPages1"),"clicked");
                require(workspace->property("visible").toBool() && workspace->property("page").toInt()==1,
                        "Satellite controls did not open");
                uiObject(s,"skyTargetPicker")->setProperty("currentIndex",2);
                uiObject(s,"rotatorProtocolChoice")->setProperty("currentIndex",2);
                uiObject(s,"rotatorTargetChoice")->setProperty("currentIndex",3);
                return QJsonObject{};
            });
            add(120, "measure satellite and rotator controls, then open layers", [english,checkChoice](UiSmokeState& s) {
                if (english) {
                    require(uiObject(s,"sourceSelector")->property("displayText").toString() == "Demo source", "Source menu did not switch to English");
                    require(s.controller->bandPlanStatus() == "Using built-in band labels" && s.controller->deviceStatus() == "No device search yet",
                            "Saved status text did not switch to English");
                }
                checkChoice(s,"skyTargetPicker",english ? QStringLiteral("Equatorial radio source") : QStringLiteral("赤道坐标射电源"));
                checkChoice(s,"passPresetChoice",english ? QStringLiteral("Keep current mode and downlink") : QStringLiteral("沿用当前模式与下行频率"));
                checkChoice(s,"rotatorProtocolChoice",QStringLiteral("SPID ROT2Prog"));
                checkChoice(s,"rotatorTargetChoice",english ? QStringLiteral("Selected ADS-B aircraft") : QStringLiteral("选中的 ADS-B 飞机"));
                invokeUi(uiObject(s,"geoPages4"),"clicked");
                uiObject(s,"stationHardwareToggle")->setProperty("checked",true);
                uiObject(s,"mapFileControlsToggle")->setProperty("checked",true);
                uiObject(s,"aptBandPicker")->setProperty("currentIndex",1);
                uiObject(s,"stationAttenuationChoice")->setProperty("currentIndex",7);
                return QJsonObject{};
            });
            add(100, "measure layer and hardware selectors and open RF metrics", [english,checkChoice](UiSmokeState& s) {
                checkChoice(s,"aptBandPicker",english ? QStringLiteral("Image B") : QStringLiteral("图像 B"));
                checkChoice(s,"stationDeviceChoice",english ? QStringLiteral("LimeRFE receive front end") : QStringLiteral("LimeRFE 接收前端"));
                checkChoice(s,"stationBandChoice",english ? QStringLiteral("Wideband low") : QStringLiteral("宽带低段"));
                checkChoice(s,"stationAttenuationChoice",QStringLiteral("14 dB"));
                invokeUi(uiObject(s,"geoWorkspace"),"closeRequested");
                invokeUi(uiObject(s,"openSignalTools"),"triggered");
                invokeUi(uiObject(s,"signalToolPage13"),"clicked");
                return QJsonObject{};
            });
            add(120, "measure RF selector at this scale and language", [english,scale,checkChoice](UiSmokeState& s) {
                checkChoice(s,"rfMetricSource",english ? QStringLiteral("Pre-filter IF · passband measurement") : QStringLiteral("滤波前中频 · 通带测量"));
                if (english && scale==1) uiWindow(s,"signalToolsDialog")->grabWindow().save(QDir(s.directory).filePath("rf-metrics-en.png"));
                invokeUi(uiObject(s,"signalToolsDialog"),"close");
                return QJsonObject{{"language",s.controller->uiLanguage()},{"scale",scale}};
            });
        }
        add(40,"run and tune two independent native receiver banks",[](UiSmokeState& s){
            auto& main=*s.controller; main.setSetting("display.ui_scale",1.0); main.start();
            const double initial=main.centerFrequency();
            invokeUi(uiObject(s,"newReceiverWindow"),"clicked");
            for (auto* window : QGuiApplication::topLevelWindows()) {
                if (window==s.window || !window->title().startsWith("SDRX  ·  RX2")) continue;
                auto* ctx=QQmlEngine::contextForObject(window);
                auto* rx=ctx ? qobject_cast<AppController*>(ctx->contextProperty("app").value<QObject*>()) : nullptr;
                require(rx && rx!=&main && rx->configPath()!=main.configPath(),"New window reused main receiver or profile");
                rx->setCenterFrequency(initial+2e6); rx->start();
                require(rx->running() && main.running() && near(rx->centerFrequency(),initial+2e6) && near(initial, main.centerFrequency()),"Independent receiver retuned the main window");
                window->close(); main.stop(); main.saveNow();
                require(AppConfig::load(controller_detail::fsPath(main.configPath()), nullptr).display.language=="en", "Language preference not persisted");
                return QJsonObject{};
            }
            throw std::runtime_error("Missing independent receiver window");
        });
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
        add(0, "measure a known power from Settings and display the saved reference", [](UiSmokeState& s) {
            selftest::registration();
            auto& c = *s.controller;
            c.stop();
            require(c.applyDeviceArguments("driver=sdrx_controller_test,profile=calibration,serial=CAL-UI"), "Cannot select calibration fixture");
            c.setSourceIndex(2);
            c.setCenterFrequency(100000000);
            c.selectMode("AM"); c.setBandwidthHz(10000); c.setTunedOffset(24000);
            c.setSetting("display.calibrated_power", true); c.setSetting("display.device_curve", true);
            c.start();
            auto* dialog = uiObject(s, "settingsDialog");
            dialog->setProperty("pageIndex", 1); invokeUi(dialog, "open");
            auto* button = uiObject(s, "measurePowerPoint");
            require(pumpUntil([&] { return button->property("enabled").toBool() && c.activeMeter().value("referenceDb").toDouble() > -40; }),
                    "Reference measurement button remained unavailable");
            uiObject(s, "knownInputDbm")->setProperty("text", "-60");
            invokeUi(button, "clicked");
            auto* list = uiObject(s, "powerReferenceList");
            require(pumpUntil([&] { return list->property("count").toInt() == 1 && list->property("currentItem").value<QObject*>(); }, 6000),
                    "Settings did not display the acquired reference");
            const auto row = list->property("currentItem").value<QObject*>()->property("text").toString();
            require(row.contains("100.024000") && row.contains("-41.94"), "Settings omitted reference frequency or correction");
            require(c.powerCalibration().value("matched").toBool(), "Reference did not match the live channel");
            c.clearPowerReferences(); c.stop();
            return QJsonObject{{"displayed_reference", row}};
        });
#endif
        scheduleNext(state); return;
    }
    if (QCoreApplication::arguments().contains("--verify-native-radio")) {
        add(0, "route manual CW only to the receiver and its visible workbench using file output", [](UiSmokeState& s) {
            auto& c = *s.controller;
            auto* dialog = uiObject(s, "settingsDialog");
            auto* bench = uiObject(s, "radioWorkbench");
            dialog->setProperty("pageIndex", 6);
            invokeUi(dialog, "open");
            bench->setProperty("page", 1);
            require(c.addTxChannel("cw", {{"manualKey",true}}) &&
                    c.runTransmitter("file", {{"rate",48000},{"seconds",1}}), "Cannot start file-only CW fixture");
            const auto key = [](QObject* window, QEvent::Type type) {
                QKeyEvent event(type, Qt::Key_K, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &event);
            };
            key(uiObject(s, "audioAnalyzerWindow"), QEvent::KeyPress);
            require(!ControllerTestAccess::keyDown(c), "Audio window intercepted CW input");
            key(dialog, QEvent::KeyPress);
            require(ControllerTestAccess::keyDown(c), "Workbench did not receive K");
            key(dialog, QEvent::KeyRelease);
            require(!ControllerTestAccess::keyDown(c), "K release was lost");
            key(dialog, QEvent::KeyPress);
            QEvent deactivate(QEvent::WindowDeactivate);
            QCoreApplication::sendEvent(dialog, &deactivate);
            require(!ControllerTestAccess::keyDown(c), "Workbench lost focus with K held");
            bench->setProperty("page", 0);
            key(dialog, QEvent::KeyPress);
            require(!ControllerTestAccess::keyDown(c), "Non-transmit page intercepted CW input");
            require(pumpUntil([&]{return !c.txState()["busy"].toBool();}), "File output did not finish");
            c.removeTxChannel(0);
            return QJsonObject{};
        });
        add(0, "open native workbench and mount RTTY on the reference recording", [](UiSmokeState& s) {
            auto path = QDir(QCoreApplication::applicationDirPath()).filePath("demo/rtty_sdrx.sdriq");
            auto& c = *s.controller;
            c.loadWavFile(QUrl::fromLocalFile(path)); c.setActiveFrequency(c.centerFrequency()); c.setMuted(true);
            auto* dialog = uiObject(s, "settingsDialog"); dialog->setProperty("pageIndex", 6); invokeUi(dialog, "open");
            invokeUi(uiObject(s, "mountNativeRx"), "clicked"); c.start();
            require(c.radioChannels().size()==1, "Native RX instance was not mounted");
            return controllerState(c);
        });
        add(0, "read known text and attach a second independent decoder", [](UiSmokeState& s) {
            auto& c=*s.controller; auto row=c.radioChannels().first().toMap();
            require(row.value("text").toString().contains("SDRX TEST"), "Known RTTY message missing");
            require(c.mountReceiver("rtty",true,45.45,170,false),"Second VFO mount failed");
            return QJsonObject::fromVariantMap(row);
        });
        state->steps.back().readyTimeoutMs=12000;
        state->steps.back().ready=[](UiSmokeState& s){auto rows=s.controller->radioChannels(); return !rows.isEmpty() && rows.first().toMap()["text"].toString().contains("SDRX TEST");};
        add(0,"unmount A, keep B and write native RTTY IQ", [](UiSmokeState& s){
            auto& c=*s.controller; require(c.radioChannels().size()==2,"Second VFO missing"); c.unmountReceiver(0);
            require(c.radioChannels().size()==1 && c.radioChannels().first().toMap()["id"].toInt()==1,"VFO identities changed");
            require(c.addTxChannel("rtty",{{"text","LOOP 73"}}),"Cannot add TX module");
            require(c.armRemotePtt({{"endpoint","driver=sdrx_controller_test,profile=tx_ok"}}),"Cannot arm local test");
            uiObject(s,"txGainInput")->setProperty("text","1");
            require(!c.txState()["remoteArmed"].toBool() && c.txState()["ptt"]=="idle","QML output edit retained the grant");
            require(c.runTransmitter("file",{{"rate",48000},{"seconds",4}}),"File TX failed to start");
            return QJsonObject{};
        });
        add(0,"reopen generated IQ through the normal file source", [](UiSmokeState& s){
            auto& c=*s.controller; auto tx=c.txState(); require(!tx["file"].toString().isEmpty(),tx["status"].toString());
            c.playTxFile(); c.setActiveVfo(0); c.setActiveFrequency(c.centerFrequency());
            require(c.mountReceiver("rtty",false,45.45,170,false),"Replay RX mount failed"); c.start();
            return QJsonObject::fromVariantMap(tx);
        });
        state->steps.back().readyTimeoutMs=12000;
        state->steps.back().ready=[](UiSmokeState& s){return !s.controller->txState()["busy"].toBool();};
        add(0,"read the generated text from the live RX chain", [](UiSmokeState& s){
            auto row=s.controller->radioChannels().first().toMap(); require(row["text"].toString().contains("LOOP 73"),"Replay text missing"); require(s.unexpectedErrors==0,"Unexpected controller error");
            if (auto image=uiWindow(s,"settingsDialog")->grabWindow(); !image.isNull()) image.save(QDir(s.directory).filePath("workbench.png"));
            return QJsonObject::fromVariantMap(row);
        });
        state->steps.back().readyTimeoutMs=12000;
        state->steps.back().ready=[](UiSmokeState& s){auto rows=s.controller->radioChannels(); return !rows.isEmpty() && rows.first().toMap()["text"].toString().contains("LOOP 73");};
        add(0,"measure numbered AX.25 packets from the feature page",[](UiSmokeState& s){
            invokeUi(uiObject(s,"settingsDialog"),"close");
            invokeUi(uiObject(s,"featuresButton"),"clicked");
            uiObject(s,"geoWorkspace")->setProperty("page",4);
            invokeUi(uiObject(s,"runPacketTrial"),"clicked");
            return QJsonObject{};
        });
        add(0,"read packet measurement in the workbench",[](UiSmokeState& s){
            auto report=s.controller->packetTrial();
            require(report.value("sent").toInt()==24 && report.value("received").toInt()>0,"Missing packet trial result");
            require(s.unexpectedErrors==0,"Unexpected controller error on features page");
            return QJsonObject::fromVariantMap(report);
        });
        state->steps.back().readyTimeoutMs=8000;
        state->steps.back().ready=[](UiSmokeState& s){return s.controller->packetTrial().contains("sent");};
        add(0,"generate an APRS file for the live map",[](UiSmokeState& s){
            auto& c=*s.controller; c.stop(); c.removeTxChannel(0);
            require(c.addTxChannel("ax25",{{"source","MAP-1"},{"text","!4903.50N/07201.75W-Map test"}}) &&
                    c.runTransmitter("file",{{"rate",48000},{"seconds",3}}),"Cannot build map fixture");
            return QJsonObject{};
        });
        add(0,"mount APRS and pin the existing map beside the receiver",[](UiSmokeState& s){
            auto& c=*s.controller; c.playTxFile(); c.setActiveFrequency(c.centerFrequency());
            require(c.mountReceiver("ax25",false,45.45,170,false),"Cannot mount map receiver"); c.setZoom(1.0); c.start();
            invokeUi(uiObject(s,"geoWorkspace"),"dockRequested"); return QJsonObject{};
        });
        state->steps.back().readyTimeoutMs=4000;
        state->steps.back().ready=[](UiSmokeState& s){return !s.controller->txState()["busy"].toBool();};
        add(100,"select an RF-decoded station on the 2D map with the mouse",[](UiSmokeState& s){
            auto* map=uiObject(s,"stationMap"); auto* surface=qobject_cast<QQuickItem*>(uiObject(s,"earthSurface"));
            require(surface && surface->isVisible() && uiObject(s,"mainMapDock")->property("pinned").toBool(),"Map was not docked");
            QVector3D local; require(QMetaObject::invokeMethod(surface,"project",Q_RETURN_ARG(QVector3D,local),Q_ARG(double,-72.02917),Q_ARG(double,49.05833)),"Map projection failed");
            auto pos=surface->mapToScene(local.toPointF()); auto global=s.window->mapToGlobal(pos.toPoint());
            for(auto type:{QEvent::MouseButtonPress,QEvent::MouseButtonRelease}) {
                QMouseEvent event(type,pos,pos,global,Qt::LeftButton,type==QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,Qt::NoModifier);
                QCoreApplication::sendEvent(s.window,&event);
            }
            require(map->property("selectedUid").toString().endsWith("/ax25/MAP-1"),"APRS target not picked at its projected position");
            QWheelEvent wheel(pos,global,{},QPoint(0,120),Qt::NoButton,Qt::ControlModifier,Qt::NoScrollPhase,false);
            QCoreApplication::sendEvent(s.window,&wheel); require(map->property("zoom").toDouble()>1,"Ctrl+wheel did not zoom the map");
            return capture(s,"map-2d.png",s.window->width(),s.window->height(),false);
        });
        state->steps.back().readyTimeoutMs=9000;
        state->steps.back().ready=[](UiSmokeState& s){
            const auto shown=uiObject(s,"stationMap")->property("shown").value<QJSValue>().toVariant().toList();
            for(const auto& marker:shown) if(marker.toMap()["id"]=="MAP-1") return true;
            return false;
        };
        add(80,"keep the selected map callout anchored at the edge and hide it beyond the globe",[](UiSmokeState& s){
            auto* map=uiObject(s,"stationMap");
            auto* earth=qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"));
            auto* card=qobject_cast<QQuickItem*>(uiObject(s,"mapCallout"));
            require(earth && card && card->isVisible(), "Selected APRS station has no map callout");
            const auto station=map->property("selected").value<QJSValue>().toVariant().toMap();
            const auto lon=station.value("lon").toDouble(), lat=station.value("lat").toDouble();
            require(station.value("id")=="MAP-1", "Callout fixture did not come from APRS");
            map->setProperty("zoom",1.);
            map->setProperty("longitude",lon-165.);
            const auto point=earth->project(lon,lat);
            const auto cardPoint=card->property("markerPoint").value<QVector3D>();
            require((cardPoint-point).length()<.01 && card->x()>=0 && card->x()+card->width()<point.x()
                    && card->y()>=0 && card->y()+card->height()<=earth->height(), "Edge callout covers its station or runs off the map");
            map->setProperty("globe",true);
            map->setProperty("latitude",-lat);
            map->setProperty("longitude",lon+180.);
            require(!card->isVisible(), "Callout is visible through the back of the globe");
            map->setProperty("latitude",lat);
            map->setProperty("longitude",lon);
            require(card->isVisible() && (card->property("markerPoint").value<QVector3D>()-earth->project(lon,lat)).length()<.01,
                    "Globe rotation lost the selected station or its callout");
            QVariant traffic;
            const QVariantMap report{{"altFt",38000},{"speedKt",0.},{"course",0.},{"climbFpm",-640}};
            require(QMetaObject::invokeMethod(map,"trafficText",Q_RETURN_ARG(QVariant,traffic),Q_ARG(QVariant,QVariant(report)))
                    && traffic.toString().contains("38000 ft") && traffic.toString().contains("0.0 kn") && traffic.toString().contains("-640 ft/min"),
                    "Callout discarded a received zero speed or signed vertical rate");
            return QJsonObject{};
        });
        add(80,"check globe horizon and independent APRS layer",[](UiSmokeState& s){
            auto* map=uiObject(s,"stationMap"); auto* surface=uiObject(s,"earthSurface");
            map->setProperty("globe",true); map->setProperty("latitude",46.); map->setProperty("longitude",-72.); map->setProperty("zoom",1.);
            QVector3D back; QMetaObject::invokeMethod(surface,"project",Q_RETURN_ARG(QVector3D,back),Q_ARG(double,108.),Q_ARG(double,-46.));
            require(back.z()<0,"Antipodal target would be drawn on the visible hemisphere");
            require(QMetaObject::invokeMethod(map,"toggleLayer",Q_ARG(QVariant,QVariant("ax25"))) && map->property("selectedUid").toString().isEmpty()
                    && !uiObject(s,"mapCallout")->property("visible").toBool(),"Hidden APRS target still selected");
            QMetaObject::invokeMethod(map,"toggleLayer",Q_ARG(QVariant,QVariant("ax25")));
            return QJsonObject{};
        });
        add(100,"capture globe beside the live receiver",[](UiSmokeState& s){ return capture(s,"map-3d.png",s.window->width(),s.window->height(),false); });
        add(0,"TDOA candidates cannot replace the map observer",[](UiSmokeState& s){
            auto* map = uiObject(s,"stationMap");
            auto* wb = uiObject(s,"geoWorkspace");
            auto* lat = uiObject(s,"siteLatitude");
            auto* lon = uiObject(s,"siteLongitude");
            const auto oldLat = lat->property("text"), oldLon = lon->property("text");
            lat->setProperty("text","0"); lon->setProperty("text","179.5");
            const QVariant station = QVariantMap{{"uid","target"},{"lat",0.},{"lon",-179.5}};
            const auto range = [&] {
                QVariant result;
                require(QMetaObject::invokeMethod(map,"rangeFromSite",Q_RETURN_ARG(QVariant,result),Q_ARG(QVariant,station)),
                        "Range calculation unavailable");
                return result.toString();
            };
            const auto original=range();
            require(original.contains("111") && original.contains("90.0"),"Wrong bearing across the date line");
            wb->setProperty("tdoaResult",QVariantMap{{"fixes",QVariantList{
                QVariantMap{{"lat",30.},{"lon",10.}},QVariantMap{{"lat",31.},{"lon",11.}}}}});
            auto fixes=[&] {
                const auto markers=map->property("shown").value<QJSValue>().toVariant().toList();
                return std::count_if(markers.cbegin(),markers.cend(),[](const auto& item){return item.toMap()["kind"]=="tdoa";});
            };
            require(fixes()==2, "Computed fixes missing from the replay map");
            require(range()==original, "A TDOA result took ownership of the map reference");
            map->setProperty("hiddenKinds", QVariantList{"site"});
            require(range()==original, "Hiding the observer changed the range");
            lat->setProperty("text","");
            require(range().isEmpty() && fixes()==2 && !uiObject(s,"weekForecast")->property("enabled").toBool(),
                    "A TDOA candidate filled in for an absent observer");
            lat->setProperty("text","91");
            require(range().isEmpty() && !wb->property("siteValid").toBool(),"Invalid observer latitude was accepted");
            lat->setProperty("text","0");
            lon->setProperty("text"," ");
            require(range().isEmpty() && !wb->property("siteValid").toBool(),"Empty longitude became a Greenwich fix");
            wb->setProperty("tdoaResult",QVariantMap{});
            map->setProperty("hiddenKinds", QVariantList{});
            lat->setProperty("text",oldLat); lon->setProperty("text",oldLon);
            return QJsonObject{{"range",original}};
        });
        add(0,"follow a changing observer fix and search the offline place index",[](UiSmokeState& s){
            auto* map=uiObject(s,"stationMap"); auto* surface=qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"));
            require(surface && !surface->findPlaces(QStringLiteral("富山")).isEmpty() && !surface->findPlaces("Toyama").isEmpty(),"Missing bilingual city index");
            invokeUi(uiObject(s,"mapExpand"),"clicked");
            QMetaObject::invokeMethod(map,"changeProjection",Q_ARG(QVariant,QVariant(0)));
            map->setProperty("zoom",25.); map->setProperty("selectedUid","observer");
            invokeUi(uiObject(s,"mapFollow"),"clicked");
            uiObject(s,"siteLatitude")->setProperty("text","36.35"); uiObject(s,"siteLongitude")->setProperty("text","137.4");
            require(map->property("following").toBool() && std::abs(map->property("latitude").toDouble()-36.35)<.001 && std::abs(map->property("longitude").toDouble()-137.4)<.001,"Map did not follow a new position");
            map->setProperty("longitude",179.4);map->setProperty("latitude",67.);
            const auto projected=surface->project(-179.8,67.2), inverse=surface->coordinateAt(projected.x(),projected.y());
            require(inverse.z()>=0 && std::abs(inverse.x()+179.8)<.0001 && std::abs(inverse.y()-67.2)<.0001,"Mercator projection did not round trip across the dateline");
            auto* field=uiObject(s,"mapSearch"); field->setProperty("text",QStringLiteral("富山")); invokeUi(field,"accepted");
            require(map->property("selectedUid").toString()=="search/pin" && !map->property("following").toBool(),"Place search failed to select the city");
            map->setProperty("zoom",96.);map->setProperty("longitude",137.6);
            return QJsonObject{};
        });
        add(180,"capture regional relief and the selected city",[](UiSmokeState& s){return capture(s,"map-region.png",s.window->width(),s.window->height(),false);});
        if (QCoreApplication::arguments().contains("--verify-street-map")) {
            add(0,"open the street map at the searched city",[](UiSmokeState& s){
                auto* map=uiObject(s,"stationMap"); map->setProperty("longitude",137.23); map->setProperty("zoom",950.);
                qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"))->setStreets(true);
                return QJsonObject{};
            });
            add(200,"read visible street tiles from the real map provider",[](UiSmokeState& s){
                auto* earth=qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"));
                const auto count=earth->streetTileCount();
                require(count>=4,"Online map did not render street tiles: "+earth->streetError());
                const auto image=capture(s,"map-streets.png",s.window->width(),s.window->height(),false);
                return image;
            });
            state->steps.back().ready=[](UiSmokeState& s){return qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"))->streetTileCount()>=24;};
            state->steps.back().readyTimeoutMs=18000;
            add(0,"switch from online streets back to offline cartography",[](UiSmokeState& s){
                qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"))->setStreets(false);return QJsonObject{};
            });
        }
        add(0,"open the historical orbit and check altitude near the limb",[](UiSmokeState& s){
            auto* map=uiObject(s,"stationMap"); auto* surface=qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"));
            map->setProperty("searchPin",QVariant::fromValue(QJSValue(QJSValue::NullValue)));
            invokeUi(map,"exampleRequested");
            require(map->property("globe").toBool() && map->property("exampleDate").toString().startsWith("2000-06-27"),"Historical orbit was not clearly identified");
            const double lon=map->property("longitude").toDouble(),lat=map->property("latitude").toDouble();
            map->setProperty("latitude",0.);map->setProperty("longitude",0.);
            require(surface->project(100,0).z()<0 && surface->projectAtAltitude(100,0,900).z()>=0 && surface->projectAtAltitude(180,0,900).z()<0,"Altitude horizon or Earth occultation is wrong");
            map->setProperty("longitude",lon);map->setProperty("latitude",lat);
            const auto value=uiObject(s,"mapPassInset")->property("samples");
            const auto curve=value.metaType()==QMetaType::fromType<QJSValue>() ? value.value<QJSValue>().toVariant().toList() : value.toList();
            require(curve.size()>2,"Visible pass has no polar plot samples");
            return QJsonObject{};
        });
        add(180,"capture the elevated orbit, ground track and polar pass inset",[](UiSmokeState& s){
            auto* inset=qobject_cast<QQuickItem*>(uiObject(s,"mapPassInset"));
            require(inset && inset->isVisible() && inset->width()>100,"Polar inset is missing from the expanded globe");
            return capture(s,"map-orbit.png",s.window->width(),s.window->height(),false);
        });
        add(0,"close the orbit example and restore side by side mode",[](UiSmokeState& s){
            auto* map=uiObject(s,"stationMap");invokeUi(map,"exampleRequested");invokeUi(uiObject(s,"mapExpand"),"clicked");
            require(map->property("exampleDate").toString().isEmpty(),"Historical reference remained active");
            uiObject(s,"siteLatitude")->setProperty("text","0");uiObject(s,"siteLongitude")->setProperty("text","0");return QJsonObject{};
        });
        add(0,"load a local raster tile pack with TMS rows",[](UiSmokeState& s){
            auto* map=uiObject(s,"stationMap");
            map->setProperty("globe",false);
            const auto path=QDir(s.directory).filePath("regional-test.mbtiles");
            const auto conn=QStringLiteral("map-fixture-writer");
            {
                auto db=QSqlDatabase::addDatabase("QSQLITE",conn); db.setDatabaseName(path);require(db.open(),"Cannot write MBTiles fixture");
                QSqlQuery q(db);
                require(q.exec("CREATE TABLE IF NOT EXISTS metadata (name TEXT PRIMARY KEY,value TEXT)") &&
                    q.exec("CREATE TABLE IF NOT EXISTS tiles (zoom_level INTEGER,tile_column INTEGER,tile_row INTEGER,tile_data BLOB,PRIMARY KEY(zoom_level,tile_column,tile_row))"),"Cannot create tile schema");
                require(q.exec("INSERT OR REPLACE INTO metadata VALUES ('format','png'),('center','80,30,1'),('name','Bench chart')"),"Cannot write tile metadata");
                for(int tms=0;tms<2;++tms) {
                    QImage tile(256,256,QImage::Format_RGB32);tile.fill(tms ? QColor("#c44d87") : QColor("#27a78a"));
                    QByteArray png;QBuffer buffer(&png);buffer.open(QIODevice::WriteOnly);require(tile.save(&buffer,"PNG"),"Cannot encode test tile");
                    q.prepare("INSERT OR REPLACE INTO tiles VALUES(1,1,?,?)");q.addBindValue(tms);q.addBindValue(png);require(q.exec(),"Cannot write test tile");
                }
            }
            QSqlDatabase::removeDatabase(conn);
            QVariant error;require(QMetaObject::invokeMethod(map,"openTiles",Q_RETURN_ARG(QVariant,error),Q_ARG(QVariant,QVariant(QUrl::fromLocalFile(path)))) && error.toString().isEmpty(),"Cannot open local tile pack: "+error.toString());
            map->setProperty("zoom",3.);map->setProperty("longitude",80.);map->setProperty("latitude",30.);
            return QJsonObject{};
        });
        auto tileVisible=[](UiSmokeState& s,QColor expected){
            auto* earth=qobject_cast<QQuickItem*>(uiObject(s,"earthSurface"));
            auto image=s.window->grabWindow();
            if(!earth || image.isNull()) return false;
            const auto middle=earth->mapToScene(QPointF(earth->width()/2,earth->height()/2));
            const double ratio=image.width()/double(s.window->width());
            for(int y=-16;y<=16;y+=4) for(int x=-16;x<=16;x+=4) {
                QPoint point(qRound((middle.x()+x)*ratio),qRound((middle.y()+y)*ratio));
                if(image.rect().contains(point) && image.pixelColor(point)==expected) return true;
            }
            return false;
        };
        add(0,"read the northern TMS tile in 2D and pan the globe south",[](UiSmokeState& s){
            auto* map=uiObject(s,"stationMap");map->setProperty("globe",true);map->setProperty("latitude",-30.);return QJsonObject{};
        });
        state->steps.back().ready=[tileVisible](UiSmokeState& s){return tileVisible(s,QColor("#c44d87"));};
        state->steps.back().readyTimeoutMs=5000;
        add(0,"verify the southern raster tile in globe projection and restore the map",[](UiSmokeState& s){
            require(QMetaObject::invokeMethod(uiObject(s,"stationMap"),"clearTiles"),"Cannot restore the offline basemap");return QJsonObject{};
        });
        state->steps.back().ready=[tileVisible](UiSmokeState& s){return tileVisible(s,QColor("#27a78a"));};
        state->steps.back().readyTimeoutMs=5000;
        add(0,"project a two-channel APT image at its orbit nadir",[](UiSmokeState& s){
            auto* earth=qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"));
            require(earth,"Missing Earth surface");
            const auto utc=QDateTime::fromString("2000-06-27T18:50:19Z",Qt::ISODate);
            const QString tle="1 00005U 58002B   00179.78495062  .00000023  00000-0  28098-4 0  4753\n2 00005  34.2682 348.7242 1859667 331.7664  19.3264 10.82419157413667";
            QImage image(2080,128,QImage::Format_RGB32);
            for (int y=0;y<image.height();++y) for (int x=0;x<image.width();++x)
                image.setPixel(x,y,x>=1126 && x<2035 ? qRgb(255,0,0) : qRgb(0,0,255));
            const auto pos=radio::satellitePosition(tle,0,0,100e6,utc.addSecs(32),false);
            auto* map=uiObject(s,"stationMap");
            map->setProperty("latitude",pos.value("lat"));map->setProperty("longitude",pos.value("lon"));map->setProperty("zoom",5.);
            image.setText("sdrx:first_line_utc", utc.toString(Qt::ISODate));
            const auto path = QDir(s.directory).filePath("apt-with-line-time.png");
            require(image.save(path, "PNG") && earth->loadAptFile(QUrl::fromLocalFile(path),tle,{},1).isEmpty() && earth->cloudLoaded(),
                    "Cannot register channel B from the stored first-line UTC");
            require(!earth->loadAptScan(image,tle,"2000-06-27",0).isEmpty() && earth->cloudLoaded(),"Invalid timestamp replaced the overlay");
            return QJsonObject{};
        });
        add(0,"verify the registered APT pixels on the globe",[](UiSmokeState& s){
            qobject_cast<EarthSurface*>(uiObject(s,"earthSurface"))->clearCloud(); return QJsonObject{};
        });
        state->steps.back().ready=[](UiSmokeState& s){
            const auto* earth=qobject_cast<QQuickItem*>(uiObject(s,"earthSurface"));
            const QImage image=s.window->grabWindow();const auto middle=earth->mapToScene(earth->boundingRect().center());
            const double ratio=image.width()/double(s.window->width());
            for(int dx=-8;dx<=8;dx+=2) for(int dy=-8;dy<=8;dy+=2) {
                const QPoint at(qRound((middle.x()+dx)*ratio),qRound((middle.y()+dy)*ratio));
                if (image.rect().contains(at)) {const auto c=image.pixelColor(at); if(c.red()>190 && c.green()<55 && c.blue()<55) return true;}
            }
            return false;
        };
        state->steps.back().readyTimeoutMs=3500;
        add(0, "switch the dock to sky view for a northern observer", [](UiSmokeState& s) {
            uiObject(s, "siteLatitude")->setProperty("text", "60");
            uiObject(s, "sourceRa")->setProperty("text", "0");
            uiObject(s, "sourceDec")->setProperty("text", "90");
            auto* button = qobject_cast<QQuickItem*>(uiObject(s, "stationProjection2"));
            require(button && button->isVisible(), "Missing sky tab");
            clickPoint(button, button->boundingRect().center());
            require(uiObject(s, "stationMap")->property("skyMode").toBool(), "Sky tab did not switch views");
            return QJsonObject{};
        });
        add(100, "pick the north celestial pole at 60 degrees above the horizon", [](UiSmokeState& s) {
            auto* sky = qobject_cast<QQuickItem*>(uiObject(s, "stationSky"));
            require(sky && sky->isVisible(), "Sky panel is hidden");
            // North is up, and a 60 degree elevation is one third of the radius from the zenith.
            clickPoint(sky, QPointF(sky->width()/2, sky->height()/2 - sky->property("radius").toDouble()/3));
            require(sky->property("selectedId").toString() == QStringLiteral("射电源"), QString("Sky pick returned '%1', body list %2, width %3, height %4, radius %5")
                        .arg(sky->property("selectedId").toString(), QString::fromUtf8(QJsonDocument::fromVariant(sky->property("aboveHorizon").value<QJSValue>().toVariant()).toJson(QJsonDocument::Compact)))
                        .arg(sky->width()).arg(sky->height()).arg(sky->property("radius").toDouble()));
            return capture(s, "map-sky.png", s.window->width(), s.window->height(), false);
        });
        state->steps.back().readyTimeoutMs = 3500;
        state->steps.back().ready = [](UiSmokeState& s) {
            const auto objects = uiObject(s, "stationSky")->property("aboveHorizon").value<QJSValue>().toVariant().toList();
            for (const auto& obj : objects) if (obj.toMap()["id"] == QStringLiteral("射电源")) return true;
            return false;
        };
        add(0, "move observer south of the selected source's horizon", [](UiSmokeState& s) {
            uiObject(s, "siteLatitude")->setProperty("text", "-60");
            return QJsonObject{};
        });
        add(0, "clear selection when the source sets", [](UiSmokeState& s) {
            require(uiObject(s, "stationSky")->property("selectedId").toString().isEmpty(), "A hidden source remained selected");
            return QJsonObject{};
        });
        state->steps.back().readyTimeoutMs = 3500;
        state->steps.back().ready = [](UiSmokeState& s) {
            return uiObject(s, "stationSky")->property("selectedId").toString().isEmpty();
        };
        add(0, "load dateline-crossing weather raster and station GeoJSON", [](UiSmokeState& s) {
            auto* earth=uiObject(s,"earthSurface");
            const QDir dir(s.directory);
            QImage raster(12,6,QImage::Format_ARGB32); raster.fill(QColor("#c0c0c0"));
            const auto image=dir.filePath("overlay-input.png");
            require(raster.save(image),"Could not prepare image overlay");
            QString err;
            require(QMetaObject::invokeMethod(earth,"loadCloud",Q_RETURN_ARG(QString,err),Q_ARG(QUrl,QUrl::fromLocalFile(image)),
                    Q_ARG(double,170.),Q_ARG(double,-20.),Q_ARG(double,-170.),Q_ARG(double,10.)) && err.isEmpty() && earth->property("cloudLoaded").toBool(),"Date line overlay failed");
            QFile beacons(dir.filePath("points.geojson"));
            require(beacons.open(QIODevice::WriteOnly),"Could not create beacon file");
            beacons.write(R"({"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"Point","coordinates":[179.5,-8]},"properties":{"name":"Station 1"}}]})"); beacons.close();
            require(QMetaObject::invokeMethod(earth,"loadBeacons",Q_RETURN_ARG(QString,err),Q_ARG(QUrl,QUrl::fromLocalFile(beacons.fileName()))) && err.isEmpty(),"GeoJSON beacon was rejected");
            const auto markers=earth->property("beacons").toList();
            require(markers.size()==1 && markers[0].toMap()["lon"].toDouble()==179.5,"Imported beacon was misplaced");
            return QJsonObject{};
        });
        add(0,"mount a solar continuum observation on a running VFO",[](UiSmokeState& s){
            auto& c=*s.controller;
            c.stop(); c.setActiveVfo(0); c.unmountReceiver(0);
            c.setDemoIndex(6); c.setSourceIndex(0); c.setActiveFrequency(c.centerFrequency());
            require(c.mountReceiver("solar",false,45.45,170,false,{{"integration",.2}}), "Could not mount radiometry");
            c.start(); return QJsonObject{};
        });
        auto observationRow=[](UiSmokeState& s) {
            for (const auto& item : s.controller->radioChannels()) {
                const auto row=item.toMap(); if (row.value("key")=="solar") return row;
            }
            return QVariantMap{};
        };
        add(0,"read the live observation CSV from the recording directory",[observationRow](UiSmokeState& s){
            const auto row=observationRow(s);
            QFile file(row.value("file").toUrl().toLocalFile());
            require(file.open(QIODevice::ReadOnly), "Missing observation CSV");
            require(file.readLine().trimmed().endsWith("channel_dbfs"), "Missing radiometry header");
            const auto data=file.readLine().trimmed().split(',');
            bool ok=false; const auto db=data.value(6).toDouble(&ok);
            require(data.size()==7 && ok && std::isfinite(db) && data[1].toDouble()>=.19,"Missing integrated power measurement");
            s.controller->stop(); return QJsonObject{{"dBFS",db},{"file",file.fileName()}};
        });
        state->steps.back().readyTimeoutMs=5000;
        state->steps.back().ready=[observationRow](UiSmokeState& s){return observationRow(s).value("frames").toInt()>0;};
        const QDir appDir(QCoreApplication::applicationDirPath());
        if (QFileInfo::exists(appDir.filePath("sdrx_terrestrial.dll")) && QFileInfo::exists(appDir.filePath("qml/QtMultimedia/qmldir"))) {
            add(0,"open the TV recording and read its broadcast programme guide",[](UiSmokeState& s){
                const auto path=QDir(QCoreApplication::applicationDirPath()).filePath("demo/television.ts");
                require(QMetaObject::invokeMethod(uiObject(s,"transportViewer"),"showFile",Q_ARG(QVariant,QVariant(QUrl::fromLocalFile(path)))),"Cannot open TV viewer");
                return QJsonObject{};
            });
            add(0,"play the decoded MPEG transport stream and check the EIT title",[](UiSmokeState& s){
                const auto info=uiObject(s,"transportViewer")->property("programmeInfo").toMap();
                const auto services=info.value("services").toList();
                require(!services.isEmpty() && services[0].toMap().value("name")=="SDRX TV", "Missing SDT programme name");
                const auto events=services[0].toMap()["events"].toList();
                require(!events.isEmpty() && events[0].toMap()["title"]=="Bench pattern", "Missing EIT programme title");
                const auto apps=services[0].toMap()["apps"].toList();
                require(apps.size()==1 && apps[0].toMap()["title"]=="SDRX guide" && apps[0].toMap()["url"]=="https://example.org/broadcast/guide/index.html", "Missing application URL in the service's AIT");
                require(QMetaObject::invokeMethod(uiObject(s,"televisionVideo"),"play"), "Cannot start MPEG video");
                return QJsonObject{};
            });
            state->steps.back().readyTimeoutMs=4500;
            state->steps.back().ready=[](UiSmokeState& s){return !uiObject(s,"transportViewer")->property("programmeInfo").toMap().isEmpty();};
            add(0,"render a TV frame in the desktop viewer",[](UiSmokeState& s){
                auto* video=uiObject(s,"televisionVideo");
                require(video->property("hasVideo").toBool() && video->property("position").toLongLong()>0,
                        QString("No decoded TV video: %1").arg(video->property("errorText").toString()));
                return capture(s,"television.png",s.window->width(),s.window->height(),false);
            });
            state->steps.back().readyTimeoutMs=5000;
            state->steps.back().ready=[](UiSmokeState& s){auto* v=uiObject(s,"televisionVideo");return v->property("hasVideo").toBool() && v->property("position").toLongLong()>=150;};
        }
        scheduleNext(state); return;
    }
    add(0, "prepare multisignal demo and four memories", [](UiSmokeState& s) {
        require(QDir().mkpath(s.directory), "Cannot create screenshot directory");
        auto& c = *s.controller;
        c.setMuted(true);
        c.setDemoIndex(6);
        c.setCenterFrequency(100000000.0);
        c.setZoom(1.0);
        c.setPeakHold(false);
        c.setFftSize(4096);
        c.setSplitFraction(0.45);
        const auto originalCount = c.bookmarks().size();
        addDemoBookmarks(c);
        require(c.bookmarks().size() == originalCount + 4, "Could not add the four demonstration memories");
        s.window->showNormal();
        s.window->raise();
        s.window->requestActivate();
        resizeWindow(s, 1440, 900);
        c.start();
        markSource(s, "initial multisignal demonstration");
        require(c.running() && c.muted(), "Muted demonstration receiver did not start");
        return controllerState(c);
    });
    add(2200, "capture main 1440x900", [](UiSmokeState& s) {
        return capture(s, "01-main.png");
    });
    add(0, "move the sample window across the primary demo station", [](UiSmokeState& s) {
        auto* spectrum = uiObject(s, "receiverSpectrum");
        require(near(spectrum->property("peakOffset").toDouble(), 25000, 2500), "Expected demo peak above the original center");
        s.controller->setCenterFrequency(100040000);
        return controllerState(*s.controller);
    });
    add(700, "capture the same RF station below the new center", [](UiSmokeState& s) {
        auto* spectrum = uiObject(s, "receiverSpectrum");
        require(spectrum->property("hasPeak").toBool() && near(spectrum->property("peakOffset").toDouble(), -15000, 2500),
                "Retuned FFT peak did not move from +25 kHz to -15 kHz");
        auto result = capture(s, "22-demo-retuned.png");
        s.controller->recallDemoStation();
        return result;
    });
    add(0, "click frequency digit halves, wheel by decade and switch VFO B", [](UiSmokeState& s) {
        auto& c = *s.controller;
        auto* field = qobject_cast<QQuickItem*>(uiObject(s, "centerFrequencyInput"));
        require(field && field->isVisible() && field->isEnabled(), "Source centre field unavailable");
        const double offset = c.tunedOffset(), start = c.centerFrequency();
        const auto digitPoint = [](QQuickItem* item, int digit, double half) {
            auto* cell = qobject_cast<QQuickItem*>(findUiObject(item, item->objectName()+"Cell"+QString::number(digit)));
            require(cell && cell->isVisible() && cell->width() > 4, "Missing visible frequency cell");
            return cell->mapToScene(QPointF(cell->width()/2, cell->height()*half));
        };
        const auto click = [&](QQuickItem* item, int digit, double half) {
            const QPointF pos = digitPoint(item, digit, half), global = s.window->mapToGlobal(pos.toPoint());
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, pos, pos, global, Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(s.window, &event);
            }
        };
        const auto tick = [&](int digit, int angle) {
            const auto pos = digitPoint(field, digit, 0.5);
            QWheelEvent event(pos, s.window->mapToGlobal(pos.toPoint()), {}, QPoint(0, angle),
                              Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(s.window, &event);
        };
        auto* top = qobject_cast<QQuickItem*>(uiObject(s, "topFrequencyInput"));
        require(top && field->property("text").toString() == "0.100.000.000 Hz", "Unexpected grouped frequency display");
        // The full column remains clickable above and below the painted keycap.
        for (auto* input : {field, top}) {
            auto* units=qobject_cast<QQuickItem*>(findUiObject(input,input->objectName()+"Cell12"));
            require(units && near(units->height(),input->height()) && units->width()>=14,
                    "Tuning digits did not use the available hit area");
        }
        click(field, 12, 0.97); // borrow across all the zeroes
        require(near(c.centerFrequency(), start - 1) && field->property("text").toString() == "0.099.999.999 Hz", "Lower digit half missed the borrow");
        click(field, 12, 0.03);
        click(field, 9, 0.25); // separator does not tune
        require(near(c.centerFrequency(), start) && near(c.tunedOffset(), offset), "Upper digit half missed the carry");
        click(top, 7, 0.25); // 10 kHz on active A
        require(near(c.tunedOffset(), offset + 10000) && near(c.centerFrequency(), start), "Top digit moved the wrong tuning control");
        click(top, 7, 0.75);
        tick(4, 120);  // units of MHz
        require(near(c.centerFrequency(), start + 1e6), "Centre wheel missed the MHz digit");
        tick(8, -240); // thousands of Hz, two notches
        tick(12, 60);
        require(near(c.centerFrequency(), start + 998000), "Partial notch changed the centre early");
        tick(12, 60);
        require(near(c.centerFrequency(), start + 998001) && near(c.tunedOffset(), offset), "Centre wheel has the wrong step or moved the NCO");
        click(field, 13, 0.5); // Hz suffix enters editable MHz representation
        require(field->hasActiveFocus() && field->property("text").toString().endsWith("MHz"), "Hz did not enter exact frequency editing");
        require(field->setProperty("text", "7.100000 MHz"), "Cannot type an exact centre");
        invokeUi(field, "accepted");
        require(near(c.centerFrequency(), 7.1e6) && field->property("text").toString() == "0.007.100.000 Hz", "Exact centre entry failed");
        require(!findUiObject(s.window, "toggleVfoB") && !findUiObject(s.window, "secondaryEnabled"), "Duplicate B controls");
        auto* b = uiObject(s, "selectVfoB");
        auto* overlay = uiObject(s, "vfoOverlay1");
        require(!b->property("visible").toBool() && !overlay->property("visible").toBool(), "Disabled B is still shown");
        invokeUi(uiObject(s, "addVfo"), "clicked");
        require(c.activeVfo() == 1 && overlay->property("visible").toBool(), "Adding a VFO did not select B");
        const double bStart = c.activeFrequency(), aStart = c.tunedFrequency();
        click(top, 12, 0.75);
        require(near(c.activeFrequency(), bStart - 1) && near(c.tunedFrequency(), aStart), "B digit changed the wrong VFO");
        invokeUi(uiObject(s, "selectVfoA"), "clicked");
        require(c.activeVfo() == 0 && b->property("visible").toBool(), "Selecting A unexpectedly disabled B");
        invokeUi(b, "clicked");
        invokeUi(uiObject(s, "removeVfo"), "clicked");
        require(c.activeVfo() == 0 && !b->property("visible").toBool() && !overlay->property("visible").toBool(),
                "Closing B did not restore single-channel operation");
        invokeUi(uiObject(s, "spectrumOverviewButton"), "clicked");
        return controllerState(c);
    });
    add(300, "capture the HF overview with its sampled width and frequency labels", [](UiSmokeState& s) {
        auto& c = *s.controller;
        auto* area = qobject_cast<QQuickItem*>(uiObject(s, "spectrumTuneArea"));
        auto* left = qobject_cast<QQuickItem*>(uiObject(s, "unsampledLeft"));
        auto* right = qobject_cast<QQuickItem*>(uiObject(s, "unsampledRight"));
        const double span = c.sampleRate() / c.zoom();
        require(area && left && right && left->isVisible() && right->isVisible() && near(span, 8e6), "Missing 8 MHz overview");
        const double shown = area->width() - left->width() - right->width();
        require(near(left->width(), right->width()) && near(shown / area->width(), c.sampleRate() / span, 1e-6)
                && near(uiObject(s, "receiverSpectrum")->property("zoom").toDouble(), c.zoom()), "RF coordinates disagree with the renderer");
        require(near(uiObject(s, "spectrumSpanInput")->property("value").toDouble(), 8e6), "Span field truncated the overview");
        const auto screenshot = capture(s, "21-hf-overview.png");
        invokeUi(uiObject(s, "spectrumFullSpanButton"), "clicked");
        c.setCenterFrequency(100e6);
        return screenshot;
    });
    add(0, "select and drag VFO B on the actual spectrum", [](UiSmokeState& s) {
        auto& c = *s.controller;
        const double a = c.tunedFrequency();
        const double b = c.centerFrequency() - 50000.0;
        require(c.setSetting("secondary.mode", "NFM") && c.setSetting("secondary.frequency", b)
                && c.setSetting("secondary.enabled", true), "Cannot prepare VFO B");
        auto* area = qobject_cast<QQuickItem*>(uiObject(s, "spectrumTuneArea"));
        require(area != nullptr && area->width() > 100, "Spectrum pointer area is not laid out");
        const auto point = [&](double hz) {
            const double left = c.centerFrequency() + c.viewOffset() - c.sampleRate() / c.zoom() * 0.5;
            return area->mapToScene(QPointF((hz - left) * c.zoom() / c.sampleRate() * area->width(), area->height() * 0.15));
        };
        const auto mouse = [&](QEvent::Type type, double hz, Qt::MouseButton button, Qt::MouseButtons buttons) {
            const auto local = point(hz);
            const QPointF global = s.window->mapToGlobal(local.toPoint());
            QMouseEvent event(type, local, local, global, button, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(s.window.data(), &event);
        };
        mouse(QEvent::MouseButtonPress, b, Qt::LeftButton, Qt::LeftButton);
        const bool bSelected = c.activeVfo() == 1;
        mouse(QEvent::MouseMove, b + 5000.0, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, b + 5000.0, Qt::LeftButton, Qt::NoButton);
        const double movedB = c.settings().value("secondary.frequency").toDouble();
        require(c.setSetting("secondary.enabled", false), "Could not restore the disabled VFO B");
        require(bSelected && near(c.tunedFrequency(), a) && near(movedB, b + 5000.0),
                "Dragging B did not tune only the selected VFO");
        return QJsonObject{{"a_hz", a}, {"b_hz", movedB}};
    });
    add(0, "edit the display range from the spectrum toolbar", [](UiSmokeState& s) {
        auto& c = *s.controller;
        const double original = c.dbMin();
        const double originalMax = c.dbMax();
        invokeUi(uiObject(s, "spectrumLevelsButton"), "clicked");
        auto* popup = uiObject(s, "spectrumLevelsPopup");
        require(popup->property("visible").toBool(), "Spectrum scale popup did not open");
        auto* lower = uiObject(s, "spectrumDbMinQuick");
        require(lower->setProperty("value", -105), "Cannot set spectrum minimum");
        invokeUi(lower, "valueModified");
        const bool applied = near(c.dbMin(), -105.0);
        c.setDbMax(18.0);
        c.setDbMin(-2.0); // Reset must not clamp against the old minimum.
        invokeUi(uiObject(s, "spectrumLevelsReset"), "clicked");
        auto* spectrum = uiObject(s, "receiverSpectrum");
        auto reset = [&] {
            return near(c.dbMin(), -120.0) && near(c.dbMax(), -10.0)
                && near(spectrum->property("dbMin").toDouble(), -120.0) && near(spectrum->property("dbMax").toDouble(), -10.0);
        };
        const bool resetFromHigh = reset();
        require(c.setSetting("display.waterfall_db_min", -100.0) && c.setSetting("display.waterfall_db_max", -40.0)
                    && c.setSetting("display.waterfall_independent", true), "Cannot set independent waterfall colors");
        c.setDbMin(-190.0);
        c.setDbMax(-180.0); // Reset must not clamp the renderer against the old maximum.
        invokeUi(uiObject(s, "spectrumLevelsReset"), "clicked");
        const bool resetFromLow = reset();
        require(near(spectrum->property("waterfallDbMin").toDouble(), -100) && near(spectrum->property("waterfallDbMax").toDouble(), -40),
                "Changing the spectrum scale changed the independent waterfall scale");
        require(c.setSetting("display.waterfall_independent", false) && near(spectrum->property("waterfallDbMin").toDouble(), c.dbMin())
                    && near(spectrum->property("waterfallDbMax").toDouble(), c.dbMax()), "The waterfall did not rejoin the spectrum scale");
        c.setDbMin(original);
        c.setDbMax(originalMax);
        invokeUi(popup, "close");
        require(applied && resetFromHigh && resetFromLow, "Spectrum range edit or atomic reset did not reach the renderer");
        return QJsonObject{{"db_min_tested", -105}, {"reset_high_range", resetFromHigh}, {"reset_low_range", resetFromLow}};
    });
    add(0, "switch from color to single-color spectrum fill without changing the waterfall palette", [](UiSmokeState& s) {
        auto* button = uiObject(s, "spectrumFillButton");
        auto* spectrum = uiObject(s, "receiverSpectrum");
        const int waterfallPalette = s.controller->colormap();
        require(button->property("visible").toBool() && s.controller->settings().value("display.color_trace").toBool()
                    && spectrum->property("colorTrace").toBool(), "Color spectrum fill was not enabled by default");
        invokeUi(button, "clicked");
        require(!spectrum->property("colorTrace").toBool() && !s.controller->settings().value("display.color_trace").toBool()
                    && s.controller->colormap() == waterfallPalette && spectrum->property("colormap").toInt() == waterfallPalette,
                "Spectrum fill switch did not reach the renderer or modified the waterfall palette");
        return QJsonObject{{"color_fill", false}, {"waterfall_palette", waterfallPalette}};
    });
    add(150, "capture single-color spectrum fill and restore color", [](UiSmokeState& s) {
        const auto result = capture(s, "11-spectrum-single-color.png");
        invokeUi(uiObject(s, "spectrumFillButton"), "clicked");
        require(uiObject(s, "receiverSpectrum")->property("colorTrace").toBool(), "Color fill did not return after toggling it on");
        return result;
    });
    add(0, "enter an out-of-window frequency through the live topbar", [](UiSmokeState& s) {
        auto& c = *s.controller;
        c.setFreeTuning(true);
        auto* input = uiObject(s, "topFrequencyInput");
        require(input->property("visible").toBool(), "Live frequency entry is hidden");
        require(input->setProperty("text", QStringLiteral("145.500 MHz")), "Cannot fill the live frequency input");
        invokeUi(input, "accepted");
        require(near(c.tunedFrequency(), 145500000.0) && !near(c.centerFrequency(), 100000000.0),
                "Live frequency input did not move the demonstration to its requested band");
        require(near(c.tunedOffset(), 25000.0), "Free tuning lost the VFO offset");
        return controllerState(c);
    });
    add(200, "verify live mode and bandwidth controls then restore the demo", [](UiSmokeState& s) {
        auto& c = *s.controller;
        auto* mode = uiObject(s, "activeModeInput");
        const int am = c.demodModes().indexOf("AM");
        require(am >= 0 && mode->setProperty("currentIndex", am), "Cannot select AM in the live mode control");
        require(QMetaObject::invokeMethod(mode, "activated", Qt::DirectConnection, Q_ARG(int, am)), "Cannot activate the live mode control");
        require(c.demodIndex() == am, "Live mode control did not reach the receiver");
        auto* bandwidth = uiObject(s, "bandwidthInput");
        require(bandwidth->setProperty("value", 10000), "Cannot edit the live bandwidth control");
        invokeUi(bandwidth, "valueModified");
        require(near(c.bandwidthHz(), 10000.0), "Live bandwidth control did not reach the receiver");
        c.setCenterFrequency(100000000.0);
        c.selectMode("NFM");
        c.setTunedOffset(25000.0);
        return controllerState(c);
    });
    add(0, "exercise the squelch switch and retain its threshold", [](UiSmokeState& s) {
        auto& c = *s.controller;
        const bool originalEnabled = c.settings().value("audio.squelch_enabled").toBool();
        const double originalThreshold = c.squelchDb();
        auto* toggle = uiObject(s, "squelchEnabledToggle");
        auto* slider = uiObject(s, "squelchThresholdSlider");
        require(toggle->property("visible").toBool() && toggle->setProperty("checked", true), "Squelch toggle is unavailable");
        invokeUi(toggle, "toggled");
        require(slider->property("enabled").toBool(), "Enabling squelch did not enable its threshold control");
        require(QMetaObject::invokeMethod(slider, "moved", Qt::DirectConnection, Q_ARG(double, -77.0)), "Cannot move the squelch threshold slider");
        require(near(c.squelchDb(), -77.0), "Threshold control did not reach the receiver");
        require(toggle->setProperty("checked", false), "Cannot turn squelch off");
        invokeUi(toggle, "toggled");
        require(!c.settings().value("audio.squelch_enabled").toBool() && !slider->property("enabled").toBool()
                    && near(c.squelchDb(), -77.0), "Disabling squelch lost its threshold or left its control enabled");
        require(toggle->setProperty("checked", true), "Cannot turn squelch back on");
        invokeUi(toggle, "toggled");
        require(c.settings().value("audio.squelch_enabled").toBool() && slider->property("enabled").toBool()
                    && near(slider->property("value").toDouble(), -77.0), "Squelch did not restore its retained threshold");
        c.setSquelchDb(originalThreshold);
        require(c.setSetting("audio.squelch_enabled", originalEnabled), "Cannot restore the squelch setting");
        return QJsonObject{{"retained_threshold_db", -77.0}};
    });
    add(0, "exercise CW pitch and AM carrier controls in their applicable modes", [](UiSmokeState& s) {
        auto& c = *s.controller;
        const auto original = c.settings();
        const auto toggleSetting = [&](const char* name, const char* key, bool value) {
            auto* control = uiObject(s, name);
            require(control->property("enabled").toBool() && control->setProperty("checked", value),
                    QStringLiteral("Radio control is unavailable: %1").arg(name));
            invokeUi(control, "toggled");
            require(c.settings().value(QString::fromLatin1(key)).toBool() == value,
                    QStringLiteral("Radio control did not reach its setting: %1").arg(key));
        };
        c.selectMode("CW");
        auto* pitch = uiObject(s, "cwShiftInput");
        require(pitch->property("enabled").toBool() && pitch->setProperty("value", 1200), "CW pitch is unavailable in CW mode");
        invokeUi(pitch, "valueModified");
        require(near(c.settings().value("demod.cw_shift_hz").toDouble(), 1200.0), "CW pitch did not reach the receiver");
        require(!uiObject(s, "antiFadingToggle")->property("enabled").toBool()
                    && !uiObject(s, "lockCarrierToggle")->property("enabled").toBool()
                    && !uiObject(s, "stickyLockToggle")->property("enabled").toBool(),
                "AM carrier controls were enabled in CW mode");
        c.selectMode("AM");
        require(!pitch->property("enabled").toBool(), "CW pitch remained editable in AM mode");
        require(c.setSetting("demod.anti_fading", false) && c.setSetting("demod.lock_carrier", false), "Cannot prepare AM controls");
        auto* sticky = uiObject(s, "stickyLockToggle");
        require(!sticky->property("enabled").toBool(), "Sticky lock was enabled without carrier tracking");
        toggleSetting("antiFadingToggle", "demod.anti_fading", true);
        require(sticky->property("enabled").toBool(), "Anti-fading did not enable sticky lock");
        toggleSetting("stickyLockToggle", "demod.sticky_lock", true);
        toggleSetting("lockCarrierToggle", "demod.lock_carrier", true);
        toggleSetting("antiFadingToggle", "demod.anti_fading", false);
        require(sticky->property("enabled").toBool(), "Carrier lock did not retain the sticky-lock option");
        toggleSetting("lockCarrierToggle", "demod.lock_carrier", false);
        require(!sticky->property("enabled").toBool(), "Sticky lock remained enabled after both tracking options were disabled");
        for (const char* key : {"demod.cw_shift_hz", "demod.anti_fading", "demod.lock_carrier", "demod.sticky_lock"})
            require(c.setSetting(QString::fromLatin1(key), original.value(QString::fromLatin1(key))), "Cannot restore radio settings");
        c.selectMode(original.value("demod.mode").toString());
        c.setBandwidthHz(original.value("demod.bandwidth_hz").toDouble());
        return QJsonObject{{"cw_pitch_hz_checked", 1200}, {"am_tracking_controls_checked", true}};
    });
    add(0, "select RAW on both receivers and exercise IQ input toggles", [](UiSmokeState& s) {
        auto& c = *s.controller;
        const auto original = c.settings();
        const int raw = c.demodModes().indexOf("RAW");
        require(raw >= 0, "RAW is missing from the radio mode list");
        auto* primary = uiObject(s, "activeModeInput");
        require(primary->setProperty("currentIndex", raw)
                    && QMetaObject::invokeMethod(primary, "activated", Qt::DirectConnection, Q_ARG(int, raw)),
                "Cannot choose RAW on the primary receiver");
        require(c.demodModes().value(c.demodIndex()) == "RAW", "RAW selection did not reach VFO A");
        invokeUi(uiObject(s, "addVfo"), "clicked");
        invokeUi(uiObject(s, "selectVfoB"), "clicked");
        require(c.activeVfo() == 1 && primary->property("enabled").toBool() && primary->setProperty("currentIndex", raw)
                    && QMetaObject::invokeMethod(primary, "activated", Qt::DirectConnection, Q_ARG(int, raw)),
                "Cannot choose RAW on the selected secondary receiver");
        require(c.settings().value("secondary.mode").toString() == "RAW", "RAW selection did not reach VFO B");
        const std::pair<const char*, const char*> inputs[] = {
            {"iqCorrectionToggle", "source.iq_correction"}, {"invertSpectrumToggle", "source.invert_spectrum"}
        };
        for (const auto& [name, key] : inputs) {
            auto* toggle = uiObject(s, name);
            for (bool value : {true, false}) {
                require(c.sourceIndex() == 0 && toggle->property("enabled").toBool()
                            && toggle->setProperty("checked", value), "IQ input toggle is unavailable for the demo");
                invokeUi(toggle, "toggled");
                require(c.settings().value(QString::fromLatin1(key)).toBool() == value, "IQ input toggle did not update the receiver");
            }
            require(c.setSetting(QString::fromLatin1(key), original.value(QString::fromLatin1(key))), "Cannot restore IQ input settings");
        }
        for (const char* name : {"directSamplingInput", "rtlAgcToggle", "hardwareAgcToggle", "offsetTuningToggle", "biasTeeToggle"})
            require(!uiObject(s, name)->property("enabled").toBool(), "A hardware-only control is enabled for the demo source");
        require(c.setSetting("secondary.enabled", false), "Cannot stop the secondary RAW receiver");
        for (const char* key : {"secondary.mode", "secondary.bandwidth_hz", "secondary.frequency", "secondary.enabled"})
            require(c.setSetting(QString::fromLatin1(key), original.value(QString::fromLatin1(key))), "Cannot restore secondary settings");
        c.selectMode(original.value("demod.mode").toString());
        c.setBandwidthHz(original.value("demod.bandwidth_hz").toDouble());
        c.setTunedOffset(25000.0);
        return QJsonObject{{"raw_primary_and_secondary", true}, {"iq_input_controls_checked", true}};
    });
    add(0, "prepare frequency fields for source sample-rate changes", [](UiSmokeState& s) {
        auto& c = *s.controller;
        s.rateTestSettings = c.settings();
        s.rateTestTunedOffset = c.tunedOffset();
        s.rateTestRunning = c.running();
        c.stop();
        c.setRequestedSampleRate(240000.0);
        c.setZoom(1.0);
        c.selectMode("WFM");
        c.setBandwidthHz(190000.0);
        require(c.setSetting("secondary.enabled", false) && c.setSetting("secondary.mode", "WFM")
                    && c.setSetting("secondary.bandwidth_hz", 190000.0)
                    && c.setSetting("secondary.frequency", c.centerFrequency() + 5000.0)
                    && c.setSetting("secondary.enabled", true), "Cannot prepare the secondary bandwidth field");
        return controllerState(c);
    });
    add(100, "verify low-rate fields then raise sample rate and both bandwidths", [](UiSmokeState& s) {
        auto evidence = frequencyControlEvidence(s);
        auto& c = *s.controller;
        c.setRequestedSampleRate(30720000.0);
        c.setBandwidthHz(20000000.0);
        require(c.setSetting("secondary.bandwidth_hz", 20000000.0), "Cannot set the wide secondary bandwidth");
        require(near(c.sampleRate(), 30720000.0) && near(c.bandwidthHz(), 20000000.0), "Could not establish the larger source range");
        return evidence;
    });
    add(100, "verify fields after sample-rate expansion then contract the source", [](UiSmokeState& s) {
        auto evidence = frequencyControlEvidence(s);
        s.controller->setRequestedSampleRate(240000.0);
        require(near(s.controller->sampleRate(), 240000.0), "Could not restore the smaller source range");
        return evidence;
    });
    add(100, "verify fields after sample-rate contraction and restore reception", [](UiSmokeState& s) {
        auto evidence = frequencyControlEvidence(s);
        auto& c = *s.controller;
        require(near(c.bandwidthHz(), c.maxBandwidthHz())
                    && near(c.settings().value("secondary.bandwidth_hz").toDouble(), c.maxBandwidthHz()),
                "Bandwidths did not contract with the available sampled spectrum");
        c.setRequestedSampleRate(s.rateTestSettings.value("source.sample_rate").toDouble());
        c.selectMode(s.rateTestSettings.value("demod.mode").toString());
        c.setBandwidthHz(s.rateTestSettings.value("demod.bandwidth_hz").toDouble());
        for (const char* key : {"secondary.mode", "secondary.bandwidth_hz", "secondary.frequency", "secondary.enabled"})
            require(c.setSetting(QString::fromLatin1(key), s.rateTestSettings.value(QString::fromLatin1(key))),
                    "Cannot restore secondary settings after checking source ranges");
        c.setActiveVfo(0);
        c.setTunedOffset(s.rateTestTunedOffset);
        c.setZoom(s.rateTestSettings.value("display.zoom").toDouble());
        c.setViewOffset(s.rateTestSettings.value("display.view_offset_hz").toDouble());
        if (s.rateTestRunning) c.start();
        markSource(s, "multisignal after sample-rate field checks");
        return evidence;
    });
    struct UiFrequencyExample { const char* input; double hz; };
    const UiFrequencyExample uiFrequencies[] = {
        {"100025000 Hz", 100025000.0}, {"100050 kHz", 100050000.0}, {"100.075 MHz", 100075000.0}
    };
    for (const auto& example : uiFrequencies) {
        const QString input = QString::fromLatin1(example.input);
        const double hz = example.hz;
        add(0, "open receive-frequency dialog", [input](UiSmokeState& s) {
            auto* dialog = uiObject(s, "frequencyDialog");
            require(dialog->setProperty("editCenter", false), "Cannot select receive-frequency editing");
            invokeUi(dialog, "open");
            return QJsonObject{{"input", input}};
        });
        add(150, "apply frequency through the QML dialog", [input, hz](UiSmokeState& s) {
            auto* dialog = uiObject(s, "frequencyDialog");
            require(dialog->property("visible").toBool(), "Frequency dialog did not become visible");
            auto* field = findUiObject(dialog, QStringLiteral("frequencyInput"));
            require(field && field->setProperty("text", input), "Cannot fill the frequency input");
            invokeUi(dialog, "applyInput");
            return QJsonObject{{"input", input}, {"expected_hz", hz}};
        });
        add(200, "verify frequency-dialog closure and exact tuning", [input, hz](UiSmokeState& s) {
            auto* dialog = uiObject(s, "frequencyDialog");
            require(!dialog->property("visible").toBool(), "Successful frequency submission did not close the dialog");
            require(near(s.controller->tunedFrequency(), hz), "QML dialog tuned to the wrong absolute frequency");
            require(near(s.controller->centerFrequency(), 100000000.0), "In-band QML tuning changed the center frequency");
            return QJsonObject{{"input", input}, {"actual_hz", s.controller->tunedFrequency()}, {"dialog_visible", false}};
        });
    }
    add(0, "open frequency dialog for invalid-input validation", [](UiSmokeState& s) {
        invokeUi(uiObject(s, "frequencyDialog"), "open");
        return QJsonObject{};
    });
    add(150, "keep invalid frequency input visible with an explanation", [](UiSmokeState& s) {
        auto* dialog = uiObject(s, "frequencyDialog");
        require(dialog->property("visible").toBool(), "Frequency dialog did not open for invalid input");
        auto* field = findUiObject(dialog, QStringLiteral("frequencyInput"));
        require(field && field->setProperty("text", "invalid MHz"), "Cannot fill the invalid frequency input");
        const double original = s.controller->tunedFrequency();
        const auto oldErrors = s.errors.size();
        {
            ExpectedErrorScope expected(s, "invalid frequency text must stay in the QML dialog");
            invokeUi(dialog, "applyInput");
        }
        require(dialog->property("visible").toBool(), "Invalid frequency closed the dialog");
        const QString message = dialog->property("validationMessage").toString();
        require(!message.trimmed().isEmpty(), "Invalid frequency has no validation message");
        require(near(s.controller->tunedFrequency(), original), "Invalid frequency changed the receiver");
        require(s.errors.size() == oldErrors + 1, "Invalid QML frequency did not report exactly one expected error");
        return QJsonObject{{"validation_message", message}, {"dialog_visible", true},
                           {"frequency_unchanged_hz", original}, {"expected_error", true}};
    });
    add(0, "close frequency dialog and open diagnostics", [](UiSmokeState& s) {
        invokeUi(uiObject(s, "frequencyDialog"), "close");
        s.controller->setTunedOffset(25000.0);
        invokeUi(uiObject(s, "diagnosticsDrawer"), "open");
        return controllerState(*s.controller);
    });
    add(250, "verify visible diagnostics contain the controller status text", [](UiSmokeState& s) {
        auto* drawer = uiObject(s, "diagnosticsDrawer");
        require(drawer->property("visible").toBool(), "Diagnostics drawer did not become visible");
        const QString text = s.controller->diagnosticsText();
        require(text.trimmed().size() > 20, "Controller diagnostics are empty");
        bool displayed = false;
        for (auto* object : drawer->findChildren<QObject*>()) {
            if (object->property("text").toString() == text) { displayed = true; break; }
        }
        require(displayed, "Diagnostics drawer does not display the controller diagnostics text");
        invokeUi(drawer, "close");
        return QJsonObject{{"visible_before_close", true}, {"displayed_text_characters", text.size()}};
    });
    add(250, "open scanner setup with the current frequency range", [](UiSmokeState& s) {
        invokeUi(uiObject(s, "scanDialog"), "open");
        return controllerState(*s.controller);
    });
    add(250, "verify scanner setup contains valid current controls", [](UiSmokeState& s) {
        auto* dialog = uiObject(s, "scanDialog");
        require(dialog->property("visible").toBool(), "Scanner setup did not become visible");
        double start = 0.0, end = 0.0, step = 0.0;
        require(AppController::parseFrequency(uiObject(s, "scanStart")->property("text").toString(), &start)
                    && AppController::parseFrequency(uiObject(s, "scanEnd")->property("text").toString(), &end)
                    && AppController::parseFrequency(uiObject(s, "scanStep")->property("text").toString(), &step),
                "Scanner dialog fields are missing or contain invalid frequency text");
        require(near(start, s.controller->scanStartHz()) && near(end, s.controller->scanEndHz())
                    && near(step, s.controller->scanStepHz()), "Scanner setup does not reflect controller settings");
        invokeUi(dialog, "close");
        return QJsonObject{{"range_start_hz", start}, {"range_end_hz", end}, {"step_hz", step}};
    });
    state->steps.push_back({0, "verify dialogs closed before recording", [](UiSmokeState& s) {
        require(!uiObject(s, "diagnosticsDrawer")->property("visible").toBool(), "Diagnostics drawer stayed open");
        require(!uiObject(s, "frequencyDialog")->property("visible").toBool(), "Frequency dialog stayed open");
        require(!uiObject(s, "scanDialog")->property("visible").toBool(), "Scanner setup stayed open");
        require(near(s.controller->tunedFrequency(), 100025000.0), "Receive frequency was not restored after dialog checks");
        return controllerState(*s.controller);
    }, [](UiSmokeState& s) {
        // Basic.Drawer uses SmoothedAnimation(velocity: 5), whose easing can
        // outlast the nominal 200 ms. Wait for its real exit state without
        // blocking event delivery or accepting an indefinitely open drawer.
        auto* drawer = findUiObject(s.window.data(), QStringLiteral("diagnosticsDrawer"));
        auto* scan = findUiObject(s.window.data(), QStringLiteral("scanDialog"));
        return drawer && !drawer->property("visible").toBool() && scan && !scan->property("visible").toBool();
    }, 2000});
    add(0, "prepare corrected and inverted IQ for a native recording round trip", [](UiSmokeState& s) {
        auto& c = *s.controller;
        require(c.setSetting("source.iq_correction", true) && c.setSetting("source.invert_spectrum", true),
                "Could not enable recorded input processing");
        c.setTunedOffset(-25000.0); // The demo's strongest channel crossed the sampling center.
        return controllerState(c);
    });
    add(200, "start IQ recording without blocking UI", [](UiSmokeState& s) {
        auto result = timedUiCall(s, "start IQ recording", [&] {
            auto& c = *s.controller;
            require(!c.recordingIq(), "IQ recorder was unexpectedly already active");
            c.toggleIqRecording();
            s.iqRecordingStarted = c.recordingIq();
            s.iqPath = c.recordingStatus();
            require(s.iqRecordingStarted, "IQ recording did not start");
        });
        result.insert("path", s.iqPath);
        return result;
    });
    state->steps.push_back({0, "retune after at least half a second at the original center", [](UiSmokeState& s) {
        auto& c = *s.controller;
        require(c.recordingIq() && uiObject(s, "centerFrequencyInput")->property("enabled").toBool(), "Center wheel is locked");
        const auto hz = c.centerFrequency(); c.setCenterFrequency(hz + 1000000.0);
        require(near(c.centerFrequency(), hz + 1000000.0) && c.recordingIq(), "RF retune interrupted recording");
        return controllerState(c);
    }, [](UiSmokeState& s) {
        return s.controller->recordingProgress().value("iq").toMap().value("seconds").toDouble() >= 0.55;
    }, 4000});
    state->steps.push_back({0, "return to the initial center after receiving samples on the new frequency", [](UiSmokeState& s) {
        s.controller->setCenterFrequency(100000000.0);
        require(near(s.controller->centerFrequency(), 100000000.0) && s.controller->recordingIq(), "Return tune interrupted recording");
        return controllerState(*s.controller);
    }, [](UiSmokeState& s) {
        return QFileInfo(s.iqPath.chopped(4) + ".part002.wav").size() > 8192;
    }, 4000});
    add(0, "protect IQ input processing while IQ recording is active", [](UiSmokeState& s) {
        auto& c = *s.controller;
        require(c.recordingIq(), "IQ recording is unavailable for input-processing protection");
        const auto originalSettings = c.settings();
        const auto oldErrors = s.errors.size();
        const std::pair<const char*, const char*> inputs[] = {
            {"iqCorrectionToggle", "source.iq_correction"}, {"invertSpectrumToggle", "source.invert_spectrum"}
        };
        ExpectedErrorScope expected(s, "IQ input processing cannot change within an IQ recording");
        for (const auto& [name, key] : inputs) {
            require(!uiObject(s, name)->property("enabled").toBool(), "An IQ input control remained enabled during recording");
            require(!c.setSetting(QString::fromLatin1(key), !originalSettings.value(QString::fromLatin1(key)).toBool()),
                    "Controller accepted an input-processing change during IQ recording");
        }
        require(c.recordingIq() && c.settings() == originalSettings && s.errors.size() == oldErrors + 2,
                "Rejected input-processing changes altered or stopped the recording, or omitted their errors");
        return QJsonObject{{"recording_active", c.recordingIq()}, {"reported_errors", 2}};
    });
    add(0, "start audio recording without blocking UI", [](UiSmokeState& s) {
        auto result = timedUiCall(s, "start audio recording", [&] {
            auto& c = *s.controller;
            require(!c.recordingAudio(), "Audio recorder was unexpectedly already active");
            c.toggleAudioRecording();
            s.audioRecordingStarted = c.recordingAudio();
            s.audioPath = c.recordingStatus();
            require(s.audioRecordingStarted, "Audio recording did not start");
        });
        result.insert("path", s.audioPath);
        return result;
    });
    add(1400, "stop IQ recording without blocking UI", [](UiSmokeState& s) {
        return timedUiCall(s, "stop IQ recording", [&] {
            if (s.controller->recordingIq()) s.controller->toggleIqRecording();
            require(s.iqRecordingStarted && !s.controller->recordingIq(), "IQ recorder did not start and close successfully");
            require(uiObject(s, "iqCorrectionToggle")->property("enabled").toBool()
                        && uiObject(s, "invertSpectrumToggle")->property("enabled").toBool(),
                    "IQ input controls did not become available after recording stopped");
        });
    });
    add(0, "stop audio recording without blocking UI", [](UiSmokeState& s) {
        return timedUiCall(s, "stop audio recording", [&] {
            if (s.controller->recordingAudio()) s.controller->toggleAudioRecording();
            require(s.audioRecordingStarted && !s.controller->recordingAudio(), "Audio recorder did not start and close successfully");
        });
    });
    add(0, "validate IQ samples and recording-side JSON booleans", [](UiSmokeState& s) {
        auto result = inspectRecording(s.iqPath, 2);
        qint64 nextStart = 0;
        for (int index = 1; index <= 3; ++index) {
            const QString path = index == 1 ? s.iqPath : s.iqPath.chopped(4) + QStringLiteral(".part%1.wav").arg(index, 3, 10, QChar('0'));
            const auto part = QJsonDocument::fromJson(readBytes(path + ".json")).object();
            const double expectedHz = index == 2 ? 101000000.0 : 100000000.0;
            require(part.value("sample_start").toInteger(-1) == nextStart && part.value("sample_count").toInteger() > 0,
                    "IQ retune split or lost sample numbers between volumes");
            require(near(part.value("center_frequency_hz").toDouble(), expectedHz), "Incorrect center frequency on an IQ volume");
            nextStart += part.value("sample_count").toInteger();
        }
        result.insert("recorded_volumes", 3);
        const auto metadata = QJsonDocument::fromJson(readBytes(s.iqPath + ".json")).object();
        for (const QString key : {QStringLiteral("iq_correction"), QStringLiteral("invert_spectrum")}) {
            require(metadata.value(key).isBool() && metadata.value(key).toBool(), "Recorded IQ processing flag was missing or not true");
            result.insert(key, true);
        }
        return result;
    });
    add(0, "validate audio RIFF chunks and nonzero unmuted recording samples", [](UiSmokeState& s) {
        require(s.controller->muted(), "Receiver was not muted during the audio recording check");
        return inspectRecording(s.audioPath, 2);
    });
    add(0, "reject newly recorded stereo audio without interrupting live reception", [](UiSmokeState& s) {
        auto& c = *s.controller;
        const int originalSource = c.sourceIndex();
        const QString originalPath = c.wavPath();
        const double originalFrequency = c.tunedFrequency();
        const auto errorCount = s.errors.size();
        ExpectedErrorScope expected(s, "audio WAV is not an IQ recording");
        c.loadWavFile(QUrl::fromLocalFile(s.audioPath));
        require(s.errors.size() == errorCount + 1 && c.running() && c.sourceIndex() == originalSource
                    && c.wavPath() == originalPath && near(c.tunedFrequency(), originalFrequency),
                "The live IQ importer accepted its stereo audio recording or interrupted reception");
        return controllerState(c);
    });
    add(0, "load the new IQ recording and preserve its frequency and processing metadata", [](UiSmokeState& s) {
        auto& c = *s.controller;
        require(s.iqRecordingStarted && QFileInfo(s.iqPath).isFile(), "New IQ recording is unavailable for playback");
        c.loadWavFile(QUrl::fromLocalFile(s.iqPath));
        markSource(s, "playback of newly recorded IQ");
        require(c.sourceIndex() == 1 && c.wavPath() == s.iqPath && c.running(), "The new IQ recording did not load and play");
        require(near(c.centerFrequency(), 100000000.0), "Recorded IQ lost the 100 MHz center-frequency metadata");
        require(c.playbackDuration() >= 0.5, "New IQ recording has insufficient playback duration");
        const QString status = c.playbackIqStatus();
        require(status.contains("IQ 校正开") && status.contains("频谱反转开")
                    && uiObject(s, "playbackIqStatus")->property("text").toString() == status
                    && !uiObject(s, "iqCorrectionToggle")->property("checked").toBool()
                    && !uiObject(s, "invertSpectrumToggle")->property("checked").toBool(),
                "IQ replay did not distinguish recording provenance from active playback processing");
        return QJsonObject{{"path", s.iqPath}, {"center_hz", c.centerFrequency()}, {"processing_status", status},
                           {"duration_seconds", c.playbackDuration()}, {"state", controllerState(c)}};
    });
    add(1600, "capture IQ playback with recording provenance and live spectrum", [](UiSmokeState& s) {
        require(s.controller->sourceIndex() == 1 && s.controller->wavPath() == s.iqPath,
                "Recorded IQ playback changed to another source");
        return capture(s, "12-iq-processing-playback.png");
    });
    add(0, "restore multisignal demo after recording round trip", [](UiSmokeState& s) {
        s.controller->setDemoIndex(6);
        require(s.controller->settings().value("source.iq_correction").toBool()
                    && s.controller->settings().value("source.invert_spectrum").toBool(),
                "Returning to live reception did not restore its input controls");
        require(s.controller->setSetting("source.iq_correction", false) && s.controller->setSetting("source.invert_spectrum", false),
                "Cannot restore the demo input defaults");
        s.controller->start();
        markSource(s, "multisignal after recorded IQ playback");
        require(s.controller->sourceIndex() == 0 && s.controller->demoIndex() == 6 && s.controller->running(),
                "Could not restore multisignal demonstration after recorded IQ playback");
        return controllerState(*s.controller);
    });
    add(500, "resize to narrow window", [](UiSmokeState& s) {
        resizeWindow(s, 1080, 720);
        return QJsonObject{{"requested_width", 1080}, {"requested_height", 720}};
    });
    add(1700, "capture narrow 1080x720", [](UiSmokeState& s) {
        return capture(s, "02-narrow.png", 1080, 720);
    });
    add(0, "open categorized settings and select 130 percent UI scale", [](UiSmokeState& s) {
        s.originalSettings = s.controller->settings();
        auto* dialog = uiObject(s, "settingsDialog");
        require(dialog->setProperty("pageIndex", 0), "Cannot select interface settings");
        invokeUi(dialog, "open");
        auto* scale = uiObject(s, "uiScaleSetting");
        s.originalSettingFontPixels = scale->property("font").value<QFont>().pixelSize();
        require(scale->setProperty("currentIndex", 2), "Cannot select 130 percent UI scale");
        require(QMetaObject::invokeMethod(scale, "activated", Qt::DirectConnection, Q_ARG(int, 2)), "Cannot activate UI scale setting");
        require(near(s.controller->settings().value("display.ui_scale").toDouble(), 1.3, .001), "UI scaling did not reach persistent settings");
        return QJsonObject{{"scale", 1.3}, {"original_font_pixels", s.originalSettingFontPixels}};
    });
    add(0, "select a system font in interface settings and preview it immediately", [](UiSmokeState& s) {
        auto* picker = uiObject(s, "uiFontSetting");
        auto* preview = uiObject(s, "uiFontPreview");
        const Theme defaults;
        const auto families = defaults.fontFamilies();
        s.automaticUiFont = preview->property("font").value<QFont>().family();
        s.originalNumericFont = uiObject(s, "topFrequencyInput")->property("font").value<QFont>().family();
        require(picker->property("visible").toBool() && picker->property("currentIndex").toInt() == 0
                    && picker->property("count").toInt() == families.size() + 1 && !families.isEmpty(),
                "Interface font picker lacked Auto or installed font names");
        int index = static_cast<int>(families.indexOf(QStringLiteral("Georgia")));
        if (index < 0) {
            index = static_cast<int>(families.front() == s.automaticUiFont && families.size() > 1);
        }
        s.selectedUiFont = families.at(index);
        require(picker->setProperty("currentIndex", index + 1) &&
                    QMetaObject::invokeMethod(picker, "activated", Qt::DirectConnection, Q_ARG(int, index + 1)),
                "Could not select a system font through the settings combo box");
        require(s.controller->uiFontFamily() == s.selectedUiFont, "Font selection did not reach the controller");
        return QJsonObject{{"families", families.size()}, {"selected", s.selectedUiFont}};
    });
    add(950, "capture chosen font at 130 percent in the narrow window", [](UiSmokeState& s) {
        auto* dialog = uiObject(s, "settingsDialog");
        require(dialog->property("visible").toBool(), "Settings dialog did not become visible");
        const int scaledFont = uiObject(s, "uiScaleSetting")->property("font").value<QFont>().pixelSize();
        require(scaledFont > s.originalSettingFontPixels, "UI scale changed its value but not the control typography");
        require(!s.selectedUiFont.isEmpty() && uiObject(s, "uiFontPreview")->property("font").value<QFont>().family() == s.selectedUiFont
                    && uiObject(s, "sourceSelector")->property("font").value<QFont>().family() == s.selectedUiFont
                    && uiObject(s, "topFrequencyInput")->property("font").value<QFont>().family() == s.originalNumericFont,
                "Font selection failed to update text controls or changed the numeric font");
        const auto persisted = AppConfig::load(controller_detail::fsPath(s.controller->configPath()), nullptr);
        require(persisted.display.font_family == s.selectedUiFont.toStdString(), "Font choice did not autosave");
        for (int index = 0; index < 5; ++index) {
            const QByteArray name = "settingsCategory" + QByteArray::number(index);
            require(uiObject(s, name.constData())->property("visible").toBool(), "A settings category is hidden");
        }
        auto* window=uiWindow(s,"settingsDialog");
        auto result = capture(s, "08-settings-scaled.png", window->width(), window->height(),true,window);
        result.insert("scaled_font_pixels", scaledFont);
        result.insert("font_family", s.selectedUiFont);
        return result;
    });
    add(0, "select audio routes in the settings dialog", [](UiSmokeState& s) {
        auto* dialog = uiObject(s, "settingsDialog");
        auto activate = [&](const char* name, int index) {
            auto* control = uiObject(s, name);
            require(control->property("visible").toBool() && control->property("enabled").toBool()
                        && control->setProperty("currentIndex", index)
                        && QMetaObject::invokeMethod(control, "activated", Qt::DirectConnection, Q_ARG(int, index)),
                    QStringLiteral("Cannot operate %1").arg(QString::fromLatin1(name)));
        };
        require(dialog->setProperty("pageIndex", 2), "Cannot open the audio settings category");
        auto* plugins = uiObject(s, "audioPluginsSetting");
        auto* agc = uiObject(s, "builtinAgcSetting");
        const bool oldPlugins = plugins->property("checked").toBool();
        const bool oldAgc = s.controller->agcEnabled();
        auto toggle = [&](QObject* control, bool value) {
            require(control->property("visible").toBool() && control->setProperty("checked", value), "Cannot edit audio switch");
            invokeUi(control, "toggled");
        };
        toggle(plugins, !oldPlugins);
        require(s.controller->settings().value("audio.plugins_enabled").toBool() != oldPlugins
                    && s.controller->agcEnabled() == oldAgc, "Mix plugin toggle also changed built-in AGC");
        toggle(agc, !oldAgc);
        require(s.controller->agcEnabled() != oldAgc && s.controller->settings().value("audio.plugins_enabled").toBool() != oldPlugins,
                "Built-in AGC toggle also changed the plugin switch");
        if (oldAgc) toggle(agc, true);
        const double previousDecay = s.controller->settings().value("audio.agc_decay_ms").toDouble();
        auto* presets = uiObject(s, "agcSpeedPresets");
        require(QMetaObject::invokeMethod(presets, "activated", Qt::DirectConnection, Q_ARG(int, 2))
                    && near(s.controller->settings().value("audio.agc_decay_ms").toDouble(), 1500), "Slow AGC preset did not apply");
        require(s.controller->setSetting("audio.agc_decay_ms", 420) && presets->property("currentIndex").toInt() == -1,
                "Custom AGC decay was misidentified as a preset");
        s.controller->setSetting("audio.agc_decay_ms", previousDecay);
        toggle(agc, oldAgc);
        toggle(plugins, oldPlugins);
        auto* output = uiObject(s, "audioOutputSelector");
        require(output->property("visible").toBool() && output->property("count").toInt() >= 1
                    && !output->property("enabled").toBool(), "Playback outputs missing or editable while running");
        invokeUi(uiObject(s, "refreshAudioOutputsButton"), "clicked");
        s.controller->stop();
        require(output->property("enabled").toBool(), "Cannot choose an output after stopping");
        if (s.controller->audioOutputs().size() > 1) {
            const auto id = s.controller->audioOutputs().at(1).toMap().value("id").toString();
            activate("audioOutputSelector", 1);
            require(s.controller->settings().value("audio.output_id").toString() == id && !id.isEmpty(),
                    "A real output endpoint did not reach the controller");
        }
        activate("audioOutputSelector", 0);
        require(s.controller->settings().value("audio.output_id").toString().isEmpty(), "System default output did not restore");
        s.controller->start();
        require(s.controller->addVfo() == 1, "Cannot add VFO B to test the audio routes");
        activate("monitorRouteSelector", 2);
        require(s.controller->settings().value("audio.monitor_route").toString() == "B", "B monitor did not reach the receiver");
        activate("monitorRouteSelector", 0);
        require(dialog->setProperty("pageIndex", 3), "Cannot open the recording settings category");
        activate("recordingRouteSelector", 1);
        require(s.controller->settings().value("recording.audio_route").toString() == "A", "A recording route did not reach the controller");
        activate("recordingRouteSelector", 0);
        require(s.controller->removeVfo(1) && uiObject(s, "recordingRouteSelector")->property("count").toInt() == 1
                && s.controller->settings()["recording.audio_route"] == "A", "Removing B left phantom recording routes");
        require(dialog->setProperty("pageIndex", 0), "Cannot restore the UI settings category");
        return QJsonObject{{"playback_outputs", output->property("count").toInt()}, {"settings_routes_exercised", true}};
    });
    add(0, "open band plan import through the real settings button", [](UiSmokeState& s) {
        const QString relativeConfig = QDir(s.directory).relativeFilePath(s.controller->configPath());
        require(!QDir::isAbsolutePath(relativeConfig) && relativeConfig != ".." && !relativeConfig.startsWith("../"),
                "Band plan UI checks require a profile inside the smoke-test output directory");
        require(s.controller->bandPlan().isEmpty(), "Band plan UI checks require an empty test profile");
        require(uiObject(s, "settingsDialog")->property("visible").toBool()
                    && uiObject(s, "settingsDialog")->property("pageIndex").toInt() == 0,
                "Interface settings are unavailable for band plan import");
        require(!uiObject(s, "exportBandPlanButton")->property("enabled").toBool()
                    && !uiObject(s, "clearBandPlanButton")->property("enabled").toBool(),
                "Export and clear should be disabled for an empty band plan");
        const QString path = QDir(s.directory).absoluteFilePath("ui-bandplan-input.xml");
        writeBytes(path, R"(<ArrayOfRangeEntry><RangeEntry minFrequency="100000000" maxFrequency="100100000" mode="NFM" bandwidth="12500" step="6250">UI test band</RangeEntry></ArrayOfRangeEntry>)");
        auto* dialog = uiObject(s, "importBandPlanDialog");
        require(dialog->setProperty("currentFolder", QUrl::fromLocalFile(QFileInfo(path).absolutePath())),
                "Cannot select the test directory for band plan import");
        auto* button = uiObject(s, "importBandPlanButton");
        require(button->property("visible").toBool() && button->property("enabled").toBool(),
                "Band plan import button is not available");
        s.bandPlanUiTestStarted = true;
        invokeUi(button, "clicked");
        return QJsonObject{{"path", path}};
    });
    add(250, "import SDRSharp XML through the actual file dialog handler", [](UiSmokeState& s) {
        require(s.bandPlanUiTestStarted, "Band plan UI test profile was not initialized");
        auto* dialog = uiObject(s, "importBandPlanDialog");
        require(dialog->property("visible").toBool(), "Band plan import button did not open its file dialog");
        const QUrl file = QUrl::fromLocalFile(QDir(s.directory).absoluteFilePath("ui-bandplan-input.xml"));
        require(dialog->setProperty("selectedFile", file) && dialog->property("selectedFile").toUrl() == file,
                "Cannot select the SDRSharp XML test file");
        // Exercise QML onAccepted directly; selecting a native OS file is not
        // part of this wiring check. Dismiss the chooser after its handler runs.
        invokeUi(dialog, "accepted");
        invokeUi(dialog, "reject");
        require(s.controller->bandPlan().size() == 1, "The import dialog handler did not load the band plan");
        const auto band = s.controller->bandPlan().first().toMap();
        require(band.value("name").toString() == "UI test band" && band.value("mode").toString() == "NFM"
                    && near(band.value("start").toDouble(), 100000000.0) && near(band.value("end").toDouble(), 100100000.0)
                    && near(band.value("bandwidth").toDouble(), 12500.0) && near(band.value("step").toDouble(), 6250.0),
                "The settings import changed SDRSharp band fields");
        require(uiObject(s, "exportBandPlanButton")->property("enabled").toBool()
                    && uiObject(s, "clearBandPlanButton")->property("enabled").toBool(),
                "Import did not enable the export and clear controls");
        return QJsonObject::fromVariantMap(band);
    });
    add(150, "open band plan export through the real settings button", [](UiSmokeState& s) {
        require(s.bandPlanUiTestStarted && s.controller->bandPlan().size() == 1, "Imported test band is unavailable");
        require(!uiObject(s, "importBandPlanDialog")->property("visible").toBool(), "Band plan import dialog stayed open");
        auto* dialog = uiObject(s, "exportBandPlanDialog");
        require(dialog->setProperty("currentFolder", QUrl::fromLocalFile(QDir(s.directory).absolutePath())),
                "Cannot select the test directory for band plan export");
        invokeUi(uiObject(s, "exportBandPlanButton"), "clicked");
        return QJsonObject{{"entries", s.controller->bandPlan().size()}};
    });
    add(250, "export band plan JSON through the actual file dialog handler", [](UiSmokeState& s) {
        require(s.bandPlanUiTestStarted, "Band plan UI test profile was not initialized");
        auto* dialog = uiObject(s, "exportBandPlanDialog");
        require(dialog->property("visible").toBool(), "Band plan export button did not open its file dialog");
        const QString path = QDir(s.directory).absoluteFilePath("ui-bandplan-export.json");
        const QUrl file = QUrl::fromLocalFile(path);
        require(dialog->setProperty("selectedFile", file) && dialog->property("selectedFile").toUrl() == file,
                "Cannot select the band plan JSON export path");
        invokeUi(dialog, "accepted");
        invokeUi(dialog, "reject");
        const auto document = QJsonDocument::fromJson(readBytes(path)).object();
        const auto bands = document.value("bands").toArray();
        require(document.value("format").toString() == "SDRX band plan" && document.value("version").toInt() == 1
                    && bands.size() == 1, "The export dialog did not write a complete band plan JSON");
        const auto band = bands.first().toObject();
        require(band.value("name").toString() == "UI test band" && band.value("mode").toString() == "NFM"
                    && near(band.value("start").toDouble(), 100000000.0) && near(band.value("end").toDouble(), 100100000.0)
                    && near(band.value("bandwidth").toDouble(), 12500.0) && near(band.value("step").toDouble(), 6250.0),
                "The settings export lost imported band fields");
        return QJsonObject{{"path", path}, {"document", document}};
    });
    add(150, "clear the imported test band through the real settings control", [](UiSmokeState& s) {
        require(s.bandPlanUiTestStarted && s.controller->bandPlan().size() == 1, "Imported test band is unavailable for clearing");
        require(!uiObject(s, "exportBandPlanDialog")->property("visible").toBool(), "Band plan export dialog stayed open");
        invokeUi(uiObject(s, "clearBandPlanButton"), "clicked");
        require(s.controller->bandPlan().isEmpty()
                    && !uiObject(s, "exportBandPlanButton")->property("enabled").toBool()
                    && !uiObject(s, "clearBandPlanButton")->property("enabled").toBool(),
                "Clear did not restore the empty band plan and disabled controls");
        const QString savedPath = QDir(QFileInfo(s.controller->configPath()).absolutePath()).filePath("bandplan.json");
        const auto saved = QJsonDocument::fromJson(readBytes(savedPath)).object();
        require(saved.value("format").toString() == "SDRX band plan" && saved.value("bands").isArray()
                    && saved.value("bands").toArray().isEmpty(), "Clear did not persist the empty test band plan");
        return QJsonObject{{"entries_after_clear", 0}, {"saved_path", savedPath}};
    });
    add(0, "spectrum settings also control the renderer and the quick-toggle state", [](UiSmokeState& s) {
        invokeUi(uiObject(s, "settingsCategory1"), "clicked");
        auto* toggle = uiObject(s, "spectrumFillSetting");
        auto* quick = uiObject(s, "spectrumFillButton");
        auto* spectrum = uiObject(s, "receiverSpectrum");
        require(toggle->property("visible").toBool(), "Spectrum style settings control missing");
        for (const int index : {0, 3}) {
            require(toggle->setProperty("currentIndex", index) &&
                    QMetaObject::invokeMethod(toggle, "activated", Qt::DirectConnection, Q_ARG(int, index)),
                    "Cannot select a spectrum style from Settings");
            const bool fill = index != 0;
            require(quick->property("checked").toBool() == fill && spectrum->property("colorTrace").toBool() == fill,
                    "Settings and spectrum toolbar fell out of sync");
        }
        return QJsonObject{{"fill_restored", true}};
    });
    add(0, "apply actual RDS noise reduction and notch controls", [](UiSmokeState& s) {
        invokeUi(uiObject(s, "settingsCategory2"), "clicked");
        require(uiObject(s, "settingsDialog")->property("pageIndex").toInt() == 2, "Audio settings category did not open");
        const std::pair<const char*, const char*> toggles[] = {
            {"rdsSetting", "audio.rds_enabled"}, {"noiseReductionSetting", "audio.noise_reduction"}, {"notchSetting", "audio.notch_enabled"}
        };
        for (const auto& [name, key] : toggles) {
            auto* toggle = uiObject(s, name);
            const bool target = !s.originalSettings.value(QString::fromLatin1(key)).toBool();
            require(toggle->property("visible").toBool() && toggle->setProperty("checked", target), "Cannot toggle an audio DSP setting");
            invokeUi(toggle, "toggled");
            require(s.controller->settings().value(QString::fromLatin1(key)).toBool() == target, "An audio DSP control did not update the controller");
        }
        return QJsonObject::fromVariantMap(s.controller->settings());
    });
    add(0, "disable deemphasis through the actual settings toggle", [](UiSmokeState& s) {
        auto* toggle = uiObject(s, "deemphasisSetting");
        require(toggle->setProperty("checked", false), "Cannot edit the deemphasis toggle");
        invokeUi(toggle, "toggled");
        require(!s.controller->deemphasis(), "Deemphasis toggle did not update the receiver");
        return QJsonObject{{"deemphasis", false}};
    });
    add(100, "verify deemphasis time disables and reenables through app settings notifications", [](UiSmokeState& s) {
        auto* time = uiObject(s, "deemphasisTimeSetting");
        require(!time->property("enabled").toBool(), "The deemphasis time selector remained enabled after switching deemphasis off");
        auto* toggle = uiObject(s, "deemphasisSetting");
        require(toggle->setProperty("checked", true), "Cannot reenable deemphasis");
        invokeUi(toggle, "toggled");
        require(s.controller->deemphasis() && time->property("enabled").toBool(),
                "The deemphasis time selector did not refresh after switching deemphasis back on");
        s.controller->setDeemphasis(s.originalSettings.value("audio.deemphasis").toBool());
        require(time->property("enabled").toBool() == s.controller->deemphasis(),
                "Direct property restoration did not refresh the settings binding");
        return QJsonObject{{"enabled", time->property("enabled").toBool()}};
    });
    add(200, "restore audio settings and normal UI scale", [](UiSmokeState& s) {
        const std::pair<const char*, const char*> toggles[] = {
            {"rdsSetting", "audio.rds_enabled"}, {"noiseReductionSetting", "audio.noise_reduction"}, {"notchSetting", "audio.notch_enabled"}
        };
        for (const auto& [name, key] : toggles) {
            auto* toggle = uiObject(s, name);
            require(toggle->setProperty("checked", s.originalSettings.value(QString::fromLatin1(key))), "Cannot restore an audio DSP toggle");
            invokeUi(toggle, "toggled");
        }
        invokeUi(uiObject(s, "settingsCategory0"), "clicked");
        auto* scale = uiObject(s, "uiScaleSetting");
        require(scale->setProperty("currentIndex", 0), "Cannot restore 100 percent UI scale");
        require(QMetaObject::invokeMethod(scale, "activated", Qt::DirectConnection, Q_ARG(int, 0)), "Cannot activate normal UI scale");
        require(near(s.controller->settings().value("display.ui_scale").toDouble(), 1.0, .001), "Normal UI scaling was not restored");
        auto* font = uiObject(s, "uiFontSetting");
        require(font->setProperty("currentIndex", 0) &&
                    QMetaObject::invokeMethod(font, "activated", Qt::DirectConnection, Q_ARG(int, 0)),
                "Cannot switch the interface back to Automatic");
        require(s.controller->uiFontFamily().isEmpty()
                    && uiObject(s, "uiFontPreview")->property("font").value<QFont>().family() == s.automaticUiFont,
                "Automatic did not restore the original UI font");
        invokeUi(uiObject(s, "settingsDialog"), "close");
        return QJsonObject{{"scale", 1.0}};
    });
    add(300, "enable the secondary receiver using its actual control", [](UiSmokeState& s) {
        require(!uiObject(s, "settingsDialog")->property("visible").toBool(), "Settings dialog stayed open");
        invokeUi(uiObject(s, "addVfo"), "clicked");
        require(s.controller->settings().value("secondary.enabled").toBool(), "VFO B toggle did not enable the receiver setting");
        return QJsonObject{{"secondary_enabled", true}};
    });
    add(550, "verify secondary DSP became active then restore it", [](UiSmokeState& s) {
        const bool active = s.controller->secondaryActive();
        invokeUi(uiObject(s, "removeVfo"), "clicked");
        require(!s.controller->settings().value("secondary.enabled").toBool(), "VFO B remained enabled after restoration");
        require(active, "VFO B was enabled in the UI but never reached the DSP worker");
        return QJsonObject{{"secondary_active_before_restore", active}};
    });
    add(0, "prepare zoom and peak hold in full-size window", [](UiSmokeState& s) {
        resizeWindow(s, 1440, 900);
        require(uiObject(s, "controlDeck")->setProperty("pageIndex", 1), "Could not select the display controls");
        auto* span = uiObject(s, "spectrumSpanInput");
        require(span->property("visible").toBool()
                    && span->setProperty("value", qRound(s.controller->sampleRate() / 4.0)),
                "The spectrum span cannot be edited from the main display");
        invokeUi(span, "valueModified");
        require(near(s.controller->zoom(), 4.0), "The span field did not set the corresponding zoom");
        invokeUi(uiObject(s, "spectrumFullSpanButton"), "clicked");
        require(near(s.controller->zoom(), 1.0) && near(s.controller->viewOffset(), 0.0), "Full span failed to reset the display window");
        auto* zoom = uiObject(s, "spectrumZoomSlider");
        require(zoom->property("visible").toBool() && zoom->setProperty("value", 3.0), "The main spectrum zoom slider is unavailable");
        invokeUi(zoom, "moved");
        require(near(s.controller->zoom(), 8.0)
                    && near(span->property("value").toDouble(), s.controller->sampleRate() / 8.0),
                "Zoom slider and numeric span did not remain synchronized");
        s.controller->setZoom(4.0);
        require(near(zoom->property("value").toDouble(), 2.0, 1e-6)
                    && near(span->property("value").toDouble(), s.controller->sampleRate() / 4.0),
                "Using the zoom controls broke synchronization with external zoom changes");
        s.controller->setZoom(8.0);
        s.controller->centerView();
        s.controller->setPeakHold(true);
        return controllerState(*s.controller);
    });
    add(2200, "capture zoom with peak hold", [](UiSmokeState& s) {
        require(near(s.controller->zoom(), 8.0) && s.controller->peakHold(), "Zoom or peak hold was not applied");
        require(uiObject(s, "controlDeck")->property("pageIndex").toInt() == 1, "Display control tab was not retained");
        require(uiObject(s, "fftSizeInput")->property("visible").toBool(), "Display tab has no visible FFT size control");
        return capture(s, "03-zoom-peak.png");
    });
    add(0, "load bundled IQ WAV and seek to two seconds", [](UiSmokeState& s) {
        auto& c = *s.controller;
        uiObject(s, "controlDeck")->setProperty("pageIndex", 0);
        c.setZoom(1.0);
        c.setPeakHold(false);
        const QString demo = QDir(QCoreApplication::applicationDirPath()).filePath("demo/demo_nfm_240k.wav");
        require(QFileInfo::exists(demo), "Bundled IQ WAV is missing");
        c.loadWavFile(QUrl::fromLocalFile(demo));
        require(c.sourceIndex() == 1 && c.wavPath() == demo && c.playbackDuration() >= 3.0, "Bundled WAV source was not loaded");
        auto* loop = uiObject(s, "fileLoopButton");
        invokeUi(loop, "clicked");
        require(!c.settings().value("source.file_loop").toBool(), "File loop button did not disable looping");
        invokeUi(loop, "clicked");
        require(c.settings().value("source.file_loop").toBool(), "File loop button did not enable looping");
        c.seekPlayback(2.0);
        markSource(s, "bundled IQ WAV after seeking");
        require(c.playbackPosition() >= 1.95 && c.playbackPosition() < 2.5, "WAV seek did not reach 2 seconds");
        return QJsonObject{{"position_seconds", c.playbackPosition()}, {"duration_seconds", c.playbackDuration()},
                           {"state", controllerState(c)}};
    });
    add(2200, "capture WAV playback", [](UiSmokeState& s) {
        require(s.controller->sourceIndex() == 1 && s.controller->running(), "WAV receiver is not running");
        auto result = capture(s, "04-wav-playback.png");
        result.insert("position_seconds", s.controller->playbackPosition());
        result.insert("duration_seconds", s.controller->playbackDuration());
        return result;
    });
    add(0, "open the real RAW IQ import dialog", [](UiSmokeState& s) {
        const QString path = QDir(s.directory).filePath("ui-import-ci16.raw");
        writeBytes(path, QByteArray::fromHex("001000f0").repeated(24000));
        auto* dialog = uiObject(s, "rawFileDialog");
        require(dialog->setProperty("sourceUrl", QUrl::fromLocalFile(path)), "Cannot set RAW import file");
        invokeUi(dialog, "open");
        return QJsonObject{{"path", path}};
    });
    add(200, "apply RAW sample rate center and format through the dialog", [](UiSmokeState& s) {
        auto* dialog = uiObject(s, "rawFileDialog");
        require(dialog->property("visible").toBool(), "RAW import dialog did not open");
        require(uiObject(s, "rawSampleRateInput")->setProperty("text", QStringLiteral("240 kSa/s")), "Cannot fill RAW sample rate");
        require(uiObject(s, "rawCenterInput")->setProperty("text", QStringLiteral("100 MHz")), "Cannot fill RAW center frequency");
        require(uiObject(s, "rawFormatInput")->setProperty("currentIndex", 1), "Cannot select ci16 RAW format");
        invokeUi(dialog, "applyInput");
        require(s.controller->sourceIndex() == 1 && near(s.controller->sampleRate(), 240000.0)
                    && near(s.controller->centerFrequency(), 100000000.0), "RAW dialog did not configure its real file source");
        return controllerState(*s.controller);
    });
    add(200, "verify RAW import completed and restore the demonstration", [](UiSmokeState& s) {
        require(!uiObject(s, "rawFileDialog")->property("visible").toBool(), "Successful RAW import left its dialog open");
        require(s.controller->wavPath().endsWith("ui-import-ci16.raw")
                    && near(s.controller->playbackDuration(), .1, 1e-6), "RAW import loaded the wrong file or duration");
        s.controller->setDemoIndex(6);
        s.controller->start();
        markSource(s, "multisignal after RAW dialog import");
        return controllerState(*s.controller);
    });
    add(0, "select WFM demonstration", [](UiSmokeState& s) {
        s.controller->setDemoIndex(2);
        markSource(s, "WFM demonstration");
        require(s.controller->running(), "WFM demonstration did not resume reception");
        return controllerState(*s.controller);
    });
    add(2500, "capture WFM demonstration", [](UiSmokeState& s) {
        require(s.controller->demoIndex() == 2 && s.controller->demodModes().value(s.controller->demodIndex()) == "WFM",
                "WFM demonstration was not selected");
        return capture(s, "05-wfm.png");
    });
    add(200, "show hardware device availability", [](UiSmokeState& s) {
        auto& c = *s.controller;
        require(uiObject(s, "controlDeck")->setProperty("pageIndex", 2), "Could not select hardware controls");
        c.stop();
        c.refreshDevices();
        require(pumpUntil([&]{return !c.deviceRefreshBusy();},5000),"Device refresh did not complete");
        const bool noDevice = c.deviceIndex() < 0;
        if (noDevice) {
            ExpectedErrorScope expected(s, "hardware reception must fail when no device is present");
            c.setSourceIndex(2);
            const auto oldErrors = s.errors.size();
            c.start();
            require(!c.running(), "Missing hardware incorrectly started a receiver");
            require(s.errors.size() > oldErrors, "Missing hardware did not emit an explanatory error");
            require(!c.deviceStatus().isEmpty(), "Missing hardware has no explanatory status");
        } else {
            c.setSourceIndex(2);
        }
        require(c.sourceIndex() == 2, "Hardware selection silently reverted to a demonstration source");
        return QJsonObject{{"no_device", noDevice}, {"device_status", c.deviceStatus()},
                           {"state", controllerState(c)}};
    });
    add(200, "edit custom sample rate through the actual device control", [](UiSmokeState& s) {
        auto& c = *s.controller;
        auto* input = uiObject(s, "sampleRateInput");
        require(input->property("visible").toBool() && input->property("editable").toBool(),
                "Sample-rate control is hidden or cannot accept a custom rate");
        const bool noDevice = c.deviceIndex() < 0;
        const double expected = noDevice ? 30720000.0 : c.requestedSampleRate();
        require(input->setProperty("editText", noDevice ? QStringLiteral("30.72 MSa/s") : QString::number(expected, 'f', 0) + " Hz"),
                "Could not enter a custom sample rate");
        invokeUi(input, "accepted");
        require(near(c.requestedSampleRate(), expected), "Custom sampling input did not reach the controller");
        require(uiObject(s, "remoteAddressInput")->property("visible").toBool(), "Device tab does not expose its remote address field");
        return QJsonObject{{"requested_sample_rate", expected}, {"editable", true}, {"hardware_available", !noDevice}};
    });
    add(1500, "capture hardware status", [](UiSmokeState& s) {
        const auto fields = frequencyControlEvidence(s);
        auto result = capture(s, "06-hardware.png", 1440, 900, false);
        result.insert("frequency_controls", fields);
        return result;
    });
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    add(0, "apply multi-antenna and RF bandwidth controls with a mock driver", [](UiSmokeState& s) {
        selftest::registration();
        auto& c = *s.controller;
        require(c.applyDeviceArguments("driver=sdrx_controller_test,profile=staged"), "Cannot open staged mock receiver");
        auto* antennas = uiObject(s, "hardwareAntennaSelector");
        require(antennas->property("visible").toBool() && antennas->property("count").toInt() == 3
                    && QMetaObject::invokeMethod(antennas, "activated", Qt::DirectConnection, Q_ARG(int, 1)),
                "Driver antenna list is not usable in the UI");
        auto* bandwidth = uiObject(s, "hardwareBandwidthSelector");
        require(bandwidth->property("visible").toBool() && bandwidth->property("editable").toBool()
                    && bandwidth->setProperty("editText", "500 kHz"), "Bandwidth editor is unavailable");
        invokeUi(bandwidth, "accepted");
        const auto panel = c.property("devicePanel").toMap();
        require(panel.value("antenna").toString() == "RX B" && near(panel.value("bandwidth").toDouble(), 480000)
                    && uiObject(s, "hardwareStageCard")->property("visible").toBool(),
                "UI did not apply controls or display per-stage gain");
        return QJsonObject{{"antenna", "RX B"}, {"bandwidth_readback", 480000}, {"gain_stage_count", 2}};
    });
    add(5500, "capture capability-based hardware controls", [](UiSmokeState& s) {
        const auto* gain = uiObject(s, "hardwareOverallGainSlider");
        require(near(gain->property("value").toDouble(), s.controller->deviceGain()),
                "The gain slider did not follow the device range and readback");
        const auto* bandwidth = uiObject(s, "hardwareBandwidthSelector");
        require(bandwidth->property("editText").toString() == "500 kHz", "Requested bandwidth was blank or showed a rounded readback");
        return capture(s, "13-hardware-capabilities.png", 1440, 900, false);
    });
    add(0, "verify fixed-rate hardware hides unsupported settings in QML", [](UiSmokeState& s) {
        auto& c = *s.controller;
        require(c.applyDeviceArguments("driver=sdrx_controller_test,profile=fixed"), "Cannot switch to fixed-rate test receiver");
        auto* rate = uiObject(s, "sampleRateInput");
        require(rate->property("count").toInt() == 1 && !rate->property("editable").toBool()
                    && !rate->property("enabled").toBool() && !uiObject(s, "hardwareStageCard")->property("visible").toBool()
                    && !uiObject(s, "hardwareBandwidthSelector")->property("visible").toBool()
                    && !uiObject(s, "biasTeeToggle")->property("visible").toBool(),
                "Fixed hardware displayed unsupported controls or allowed a rate change");
        return QJsonObject{{"fixed_rate", c.sampleRate()}};
    });
#endif
    add(0, "open the RTL-TCP connection page from the source selector", [](UiSmokeState& s) {
        auto* selector = uiObject(s, "sourceSelector");
        if (auto* popup = selector->property("popup").value<QObject*>()) invokeUi(popup, "close");
        require(selector->setProperty("currentIndex", 3)
                    && QMetaObject::invokeMethod(selector, "activated", Qt::DirectConnection, Q_ARG(int, 3)),
                "Cannot choose RTL-TCP from the source selector");
        require(s.controller->sourceIndex() == 3 && !s.controller->running(), "Selecting RTL-TCP attempted a connection");
        require(uiObject(s, "rtlTcpHostInput")->property("visible").toBool()
                    && uiObject(s, "rtlTcpRateInput")->property("visible").toBool(), "Connection form is not visible");
        return controllerState(*s.controller);
    });
    add(250, "capture the RTL-TCP connection page", [](UiSmokeState& s) {
        return capture(s, "09-rtl-tcp.png", 1440, 900, false);
    });
    add(0, "connect to a local IQ server from the visible RTL-TCP form", [](UiSmokeState& s) {
        auto& c = *s.controller;
        auto* server = new QTcpServer(s.window.data());
        s.rtlServer = server;
        require(server->listen(QHostAddress::LocalHost), "Cannot start a local RTL-TCP fixture");
        QObject::connect(server, &QTcpServer::newConnection, server, [server] {
            auto* peer = server->nextPendingConnection();
            if (!peer) return;
            peer->write(rtlHeader());
            QObject::connect(peer, &QTcpSocket::readyRead, peer, [peer] { peer->readAll(); });
            streamRtlDemo(peer);
        });
        require(uiObject(s, "rtlTcpHostInput")->setProperty("text", "127.0.0.1")
                    && uiObject(s, "rtlTcpPortInput")->setProperty("text", QString::number(server->serverPort()))
                    && uiObject(s, "rtlTcpRateInput")->setProperty("text", "250 kSa/s"), "Cannot enter the RTL-TCP form parameters");
        c.selectMode("NFM");
        c.setTunedOffset(25000.0);
        invokeUi(uiObject(s, "receiveButton"), "clicked");
        require(c.running() && near(c.sampleRate(), 250000.0), "The main receive action did not submit the RTL-TCP form");
        markSource(s, "RTL-TCP loopback, locally generated IQ");
        return controllerState(c);
    });
    add(2400, "capture FFT from the RTL-TCP loopback and disconnect", [](UiSmokeState& s) {
        auto& c = *s.controller;
        require(c.receiveReady() && c.fftFps() > 0, "RTL-TCP connection did not produce live spectra");
        auto result = capture(s, "10-rtl-tcp-receive.png");
        invokeUi(uiObject(s, "rtlTcpConnectButton"), "clicked");
        require(!c.running() && !c.receiveReady(), "The RTL-TCP disconnect button did not stop reception");
        if (s.rtlServer) s.rtlServer->deleteLater();
        return result;
    });
    add(0, "the source selector opens each hardware family without starting it", [](UiSmokeState& s) {
        auto& c = *s.controller;
        auto* selector = uiObject(s, "sourceSelector");
        require(selector->property("count").toInt() == static_cast<int>(std::size(kSourceChoices)), "Some signal sources are missing from the selector");
        for (const auto& [source, control] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"rtl_usb", "directSamplingInput"}, {"airspyhf", "sampleRateInput"}, {"hackrf", "sampleRateInput"},
                 {"audio_iq", "audioIqRateInput"}, {"funcube", "funcubeProGainInput"}, {"funcube_plus", "funcubePlusLnaInput"},
                 {"aor_iq", "aorProbeButton"}, {"spyserver", "spyGainInput"}, {"rfspace", "rfspaceAttenuationInput"}}) {
            activateCombo(s, "sourceSelector", choiceIndex(source));
            QCoreApplication::processEvents();
            require(c.sourceId() == QString::fromLatin1(source) && !c.running()
                    && uiObject(s, control)->property("visible").toBool(),
                    QStringLiteral("Source panel unavailable for %1").arg(QString::fromLatin1(source)));
        }
        return QJsonObject{{"source_count", selector->property("count").toInt()}};
    });
    add(0, "apply and restore independent AOR and RFSPACE converter offsets", [](UiSmokeState& s) {
        auto& c = *s.controller;
        const auto setShift = [&](const char* name, int hz, double expectedCenter) {
            auto* input = uiObject(s, name);
            require(input->property("visible").toBool() && input->property("enabled").toBool()
                        && input->setProperty("value", hz), "Cannot edit the source converter offset");
            invokeUi(input, "valueModified");
            require(!c.running() && c.frontendOptions().value("frequencyShiftHz").toInt() == hz
                        && near(c.centerFrequency(), expectedCenter, 0.1), "Converter offset was not applied to the displayed center");
        };
        setShift("rfspaceFrequencyShiftInput", 125000000, 150e6);
        activateCombo(s, "sourceSelector", choiceIndex("aor_iq"));
        QCoreApplication::processEvents();
        require(c.frontendOptions().value("frequencyShiftHz").toInt() == 0, "RFSPACE offset leaked into AOR IQ");
        setShift("aorFrequencyShiftInput", 10000000, 17.2e6);
        c.setCenterFrequency(18e6);
        require(near(c.centerFrequency(), 18e6, 0.1), "AOR offline tuning ignored the converter offset");
        activateCombo(s, "sourceSelector", choiceIndex("rfspace"));
        QCoreApplication::processEvents();
        require(c.frontendOptions().value("frequencyShiftHz").toInt() == 125000000
                    && near(c.centerFrequency(), 150e6, 0.1), "RFSPACE lost its converter offset when switching sources");
        setShift("rfspaceFrequencyShiftInput", 0, 25e6);
        return QJsonObject{{"rfspace_temporary_offset_hz", 125000000}, {"aor_offset_hz", 10000000}};
    });
    add(360, "capture the RFSPACE device-specific configuration", [](UiSmokeState& s) {
        auto& c = *s.controller;
        require(c.sourceId() == "rfspace" && !c.running(), "RFSPACE is not selected or has started early");
        require(uiObject(s, "rfspaceRateInput")->property("text").toString() == "245760", "RFSPACE rate default missing");
        activateCombo(s, "rfspaceBitsInput", 0);
        require(c.frontendOptions().value("bits").toInt() == 16, "RFSPACE sample format did not reach the controller");
        activateCombo(s, "rfspaceBitsInput", 1);
        const auto result = capture(s, "14-rfspace.png", 1440, 900, false);
        activateCombo(s, "sourceSelector", choiceIndex("spyserver"));
        return result;
    });
    add(0, "configure a positive SpyServer gain before a connection", [](UiSmokeState& s) {
        auto* input = uiObject(s, "spyGainInput");
        require(input->property("to").toInt() >= 17 && input->setProperty("value", 17), "SpyServer gain could not be edited offline");
        invokeUi(input, "valueModified");
        require(s.controller->frontendOptions().value("gain").toInt() == 17 && !s.controller->running(),
                "SpyServer offline gain was clamped or attempted a connection");
        return QJsonObject{{"gain", 17}};
    });
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
    add(0, "refresh a newly attached Airspy and configure its dedicated source controls", [](UiSmokeState& s) {
        auto& c = *s.controller;
        const auto panel = [&] { return c.property("devicePanel").toMap(); };
        selftest::airspyRegistration();
        selftest::mockAirspyConnected = false;
        activateCombo(s, "sourceSelector", choiceIndex("airspy"));
        require(!panel().value("isOpen").toBool(), "An absent Airspy was reported as available");
        selftest::mockAirspyConnected = true;
        c.refreshDevices();c.refreshDevices();
        require(pumpUntil([&]{return !c.deviceRefreshBusy();},5000),"Device refresh did not complete");
        require(panel().value("isOpen").toBool() && panel().value("airspyGainPresets").toBool() && !c.running(),
                "Refreshing a newly attached Airspy did not open its configuration");
        activateCombo(s, "airspyDecimationInput", 3);
        require(c.sampleRate() == 375000.0, "Software decimation did not reach the receiver rate");
        activateCombo(s, "airspyGainModeInput", 1);
        auto stages = panel().value("gainStages").toList();
        require(stages.size() == 3 && stages[0].toMap().value("value").toInt() == 6, "Linearity gain was not written to the hardware stages");
        activateCombo(s, "airspyGainModeInput", 2);
        stages = panel().value("gainStages").toList();
        require(stages[0].toMap().value("value").toInt() == 12 && !c.hardwareAgc(), "Sensitivity gain was not written to the hardware stages");
        auto* spyVerter = uiObject(s, "spyVerterEnableInput");
        require(spyVerter->setProperty("checked", true), "Cannot enable the SpyVerter control");
        invokeUi(spyVerter, "toggled");
        auto* ppm = uiObject(s, "spyVerterPpmInput");
        require(ppm->setProperty("text", "20.00"), "Cannot enter the SpyVerter calibration");
        invokeUi(ppm, "accepted");
        require(panel().value("spyVerterPpm").toDouble() == 20.0 && near(c.centerFrequency(), 7.2e6, 0.01),
                "SpyVerter calibration or displayed HF center is incorrect");
        activateCombo(s, "sourceSelector", choiceIndex("rfspace"));
        require(c.centerFrequency() == 25e6 && c.frontendOptions().value("bits").toInt() == 24, "Airspy settings leaked into RFSPACE");
        activateCombo(s, "sourceSelector", choiceIndex("airspy"));
        require(panel().value("spyVerter").toBool() && panel().value("spyVerterPpm").toDouble() == 20.0
                    && panel().value("airspyGainMode").toInt() == 2 && c.sampleRate() == 375000.0,
                "Airspy profile was lost on source switching");
        return QJsonObject{{"effective_rate", c.sampleRate()}, {"center_hz", c.centerFrequency()}, {"spyverter_ppm", 20}};
    });
    add(400, "capture the attached Airspy controls", [](UiSmokeState& s) {
        return capture(s, "15-airspy.png", 1440, 900, false);
    });
#endif
    add(0, "restore final muted multisignal demonstration", [](UiSmokeState& s) {
        auto& c = *s.controller;
        uiObject(s, "controlDeck")->setProperty("pageIndex", 0);
        c.setDemoIndex(6);
        c.setCenterFrequency(100000000.0);
        c.selectMode("NFM");
        c.setTunedOffset(25000.0);
        c.setZoom(1.0);
        c.setViewOffset(0.0);
        c.setPeakHold(false);
        c.setMuted(true);
        resizeWindow(s, 1440, 900);
        c.start();
        markSource(s, "final restored multisignal demonstration");
        return controllerState(c);
    });
    add(400, "apply the extended display controls from Settings", [](UiSmokeState& s) {
        auto* dialog = uiObject(s, "settingsDialog");
        require(dialog->setProperty("pageIndex", 1), "Cannot select display settings");
        invokeUi(dialog, "open");
        activateCombo(s, "displayThemeSetting", 1);
        invokeUi(uiObject(s, "uiAccent-b392fa"), "clicked");
        activateCombo(s, "fftSizeSetting", 7);
        activateCombo(s, "fftWindowSetting", 6);
        activateCombo(s, "spectrumFillSetting", 2);
        activateCombo(s, "spectrumPaletteSetting", 2);
        activateCombo(s, "waterfallPaletteSetting", 3);
        for (const char* name : {"markPeakSetting", "timeMarkersSetting"}) {
            auto* toggle = uiObject(s, name);
            require(toggle->setProperty("checked", true), "Cannot enable a display marker");
            invokeUi(toggle, "toggled");
        }
        const auto settings = s.controller->settings();
        require(s.controller->fftSize() == 131072 && settings.value("display.window") == "nuttall"
                    && settings.value("display.theme").toInt() == 1 && settings.value("display.accent_color") == "#b392fa"
                    && settings.value("display.fill_style").toInt() == 2
                    && settings.value("display.spectrum_colormap").toInt() == 2 && s.controller->colormap() == 3
                    && settings.value("display.mark_peak").toBool() && settings.value("display.time_markers").toBool(),
                "Display preferences did not apply independently");
        return QJsonObject{{"fft_size", 131072}, {"spectrum_palette", 2}, {"waterfall_palette", 3}};
    });
    add(1600, "capture the display settings and select spectrum only", [](UiSmokeState& s) {
        auto* window=uiWindow(s,"settingsDialog");
        const auto snapshot = capture(s, "16-display-settings.png",window->width(),window->height(),true,window);
        s.controller->setActiveVfo(0);
        s.controller->setFrequencyStep(1000.0);
        activateCombo(s, "displayViewSetting", 1);
        invokeUi(uiObject(s, "settingsDialog"), "close");
        return snapshot;
    });
    const auto checkSingleView = [](UiSmokeState& s, int view, double offsetFraction) {
        auto* area = qobject_cast<QQuickItem*>(uiObject(s, "spectrumTuneArea"));
        require(area && area->width() > 100 && area->height() > 100, "Plot interaction is unavailable");
        auto& c = *s.controller;
        require(c.settings().value("display.view").toInt() == view, "Single view preference was not applied");
        auto* timeLine = findUiObject(s.window.data(), "waterfallTimeLine0");
        require((timeLine && timeLine->property("visible").toBool()) == (view == 2), "Waterfall time grid did not follow the view");
        const auto local = area->mapToScene(QPointF(area->width() * (0.5 + offsetFraction), area->height() * 0.65));
        const QPointF global = s.window->mapToGlobal(local.toPoint());
        // QMouseEvent construction updates the pointing device's state. Deliver the press
        // before constructing its release so Qt Quick can establish the mouse grab first.
        const auto sendMouse = [&](QEvent::Type type, Qt::MouseButtons buttons) {
            QMouseEvent event(type, local, local, global, Qt::LeftButton, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(s.window.data(), &event);
        };
        sendMouse(QEvent::MouseButtonPress, Qt::LeftButton);
        const bool pressed = area->property("pressed").toBool();
        sendMouse(QEvent::MouseButtonRelease, Qt::NoButton);
        const bool released = !area->property("pressed").toBool();
        const auto expectedHz = std::round((c.centerFrequency() + c.sampleRate() * offsetFraction) / 1000.0) * 1000.0;
        if (!pressed || !released || !near(c.tunedFrequency(), expectedHz, 1.0)) {
            throw CheckFailure("Click tuning failed in a single view", {{"view", view}, {"expected_hz", expectedHz},
                               {"tuned_hz", c.tunedFrequency()}, {"plot_x", local.x()}, {"plot_y", local.y()},
                               {"press_delivered", pressed}, {"release_delivered", released}});
        }
    };
    add(400, "tune in spectrum-only view and select waterfall only", [checkSingleView](UiSmokeState& s) {
        checkSingleView(s, 1, -0.25);
        auto* dialog = uiObject(s, "settingsDialog");
        invokeUi(dialog, "open");
        activateCombo(s, "displayViewSetting", 2);
        invokeUi(dialog, "close");
        return controllerState(*s.controller);
    });
    add(500, "tune in waterfall-only view and restore both plots", [checkSingleView](UiSmokeState& s) {
        checkSingleView(s, 2, 0.29);
        auto* dialog = uiObject(s, "settingsDialog");
        invokeUi(dialog, "open");
        activateCombo(s, "displayViewSetting", 0);
        invokeUi(dialog, "close");
        return controllerState(*s.controller);
    });
    add(2300, "capture the independent palettes with live peak and waterfall times", [](UiSmokeState& s) {
        require(uiObject(s, "livePeakMarker")->property("visible").toBool()
                        && uiObject(s, "waterfallTimeLine0")->property("visible").toBool(), "Peak marker or waterfall time lines were not drawn");
        const auto snapshot = capture(s, "17-display-preview.png");
        auto& c = *s.controller;
        c.setTunedOffset(25000);
        for (const auto* key : {"display.theme", "display.accent_color", "display.fft_size", "display.window", "display.fill_style", "display.spectrum_colormap",
                                "display.colormap", "display.mark_peak", "display.time_markers"}) {
            require(c.setSetting(QString::fromLatin1(key), s.originalSettings.value(QString::fromLatin1(key))), "Cannot restore display preference");
        }
        return snapshot;
    });
    // A stats tick can fall between FFT publications on a busy machine. Wait
    // for a positive tick before taking the snapshot, preserving all frame checks.
    state->steps.back().ready=[](UiSmokeState& s){return s.controller->running() && s.controller->fftFps()>0 && s.positiveSpectrumStats>=2;};
    state->steps.back().readyTimeoutMs=4000;
    add(6200, "capture restored main window after expected error toast expires", [](UiSmokeState& s) {
        const auto& c = *s.controller;
        require(c.sourceIndex() == 0 && c.demoIndex() == 6 && c.running() && c.muted(),
                "Final demonstration state was not restored");
        require(s.lastExpectedErrorMs < 0 || s.elapsed.elapsed() - s.lastExpectedErrorMs >= 6000,
                "Expected error toast has not had six seconds to expire");
        return capture(s, "07-final.png");
    });
    add(0, "filter and edit a bookmark in the frequency manager", [](UiSmokeState& s) {
        const auto* label = uiObject(s, "spectrumBandLabel0");
        require(label->property("visible").toBool()
                    && label->property("entry").toMap().value("name").toString() == QStringLiteral("FM 调频广播"),
                "The default FM band label is missing from the spectrum");
        invokeUi(uiObject(s, "stationManagerButton"), "clicked");
        auto* manager = uiObject(s, "stationManager");
        require(manager->property("visible").toBool() && uiObject(s, "stationSearchInput")->setProperty("text", "100.025")
                    && uiObject(s, "stationList")->property("count").toInt() == 1,
                "The frequency manager did not find the matching station");
        require(QMetaObject::invokeMethod(manager, "editRequested", Qt::DirectConnection, Q_ARG(int, 0)),
                "Cannot open the selected bookmark editor");
        require(uiObject(s, "bookmarkDialog")->property("visible").toBool()
                    && uiObject(s, "bookmarkName")->setProperty("text", QStringLiteral("NFM · 100.025 MHz")),
                "Cannot edit the station name");
        invokeUi(uiObject(s, "saveBookmarkButton"), "clicked");
        require(!uiObject(s, "bookmarkDialog")->property("visible").toBool()
                    && s.controller->bookmarks().first().toMap().value("name").toString() == QStringLiteral("NFM · 100.025 MHz"),
                "The frequency manager did not save the edited station");
        require(uiObject(s, "stationSearchInput")->setProperty("text", QString{}), "Could not clear the station search");
        return QJsonObject{{"stations", uiObject(s, "stationList")->property("count").toInt()}};
    });
    add(350, "capture the visible frequency manager", [](UiSmokeState& s) {
        const auto result = capture(s, "18-frequency-manager.png");
        invokeUi(uiObject(s, "stationManager"), "close");
        return result;
    });
    add(200, "open live signal tools and check tuning, diagnostic, audio and MPX taps", [](UiSmokeState& s) {
        auto& c = *s.controller;
        c.setActiveVfo(0);
        c.setDemoIndex(2);
        invokeUi(uiObject(s, "openSignalTools"), "triggered");
        invokeUi(uiObject(s, "signalToolPage4"), "clicked");
        auto* dialog = uiObject(s, "signalToolsDialog");
        require(dialog->property("visible").toBool() && dialog->property("page").toInt() == 4,
                "Signal tools did not open the selected page");
        const auto hasTrace = [&] { return c.probeFrame().value("trace").toList().size() > 10; };
        require(pumpUntil(hasTrace, 2500) && c.probeFrame().value("lastHz").toDouble() > 57000, "MPX has no live composite");
        auto* toolsWindow=uiWindow(s,"signalToolsDialog");
        auto result = capture(s, "20-signal-tools-mpx.png", toolsWindow->width(), toolsWindow->height(), false, toolsWindow);
        invokeUi(uiObject(s, "signalToolPage2"), "clicked");
        require(pumpUntil(hasTrace, 1500) && c.probeFrame().value("lastHz").toDouble() == 24000, "Audio probe is not 48 kHz");
        invokeUi(uiObject(s, "signalToolPage0"), "clicked");
        require(pumpUntil(hasTrace, 4500) && c.probeFrame().value("firstHz").toDouble() >= -30
                && c.probeFrame().value("binHz").toDouble() < 1, "Fine tuner is missing narrow resolution samples");
        invokeUi(uiObject(s, "signalToolPage1"), "clicked");
        require(pumpUntil([&] { return c.probeFrame().contains("powerDb"); }, 1500), "No integrated IF power");
        invokeUi(uiObject(s, "captureProbeReference"), "clicked");
        require(c.probeFrame().contains("referenceDb"), "Reference power was not captured");
        activateCombo(s, "diagnosticTap", 3);
        require(pumpUntil(hasTrace, 1500) && !c.probeFrame().contains("referenceDb"), "Tap switch leaked reference power");
        c.setDemoIndex(6);
        invokeUi(uiObject(s, "signalToolPage4"), "clicked");
        require(!c.probeFrame().contains("trace"), "Non-WFM mode reused an old MPX spectrum");
        invokeUi(dialog, "close");
        return result;
    });
    add(100, "edit IF bank and record CSV in background from actual QML controls", [](UiSmokeState& s) {
        auto& c = *s.controller;
        invokeUi(uiObject(s, "openSignalTools"), "triggered");
        invokeUi(uiObject(s, "signalToolPage6"), "clicked");
        auto* dialog = uiObject(s, "signalToolsDialog");
        invokeUi(uiObject(s, "addIfNotch"), "clicked");
        require(c.ifOptions().value("notches").toList().size() == 1, "Notch editor did not add an entry");
        require(c.setIfOption("notch_enabled", true) && c.setIfOption("show_notches", true), "Cannot enable notch markers");
        require(uiObject(s, "mainIfNotch0")->property("visible").toBool(), "Missing main spectrum notch marker");
        const auto originalHz = c.activeFrequency();
        require(c.setIfOption("track", false), "Cannot anchor notch at absolute RF");
        c.setActiveFrequency(originalHz + 2000);
        require(near(c.ifOptions().value("notches").toList().at(0).toMap().value("offset").toDouble(), -1000),
                "RF-anchored notch moved with the VFO");
        c.setActiveFrequency(originalHz);
        require(c.setIfOption("track", true) && c.setSetting("secondary.enabled", true), "Cannot start VFO B");
        c.setActiveVfo(1);
        require(c.ifOptions().value("notches").toList().isEmpty(), "VFO B inherited A's notch bank");
        c.setActiveVfo(0);
        for (const char* page : {"signalToolPage7", "signalToolPage8", "signalToolPage9", "signalToolPage10", "signalToolPage3"})
            invokeUi(uiObject(s, page), "clicked");
        c.clearIfNotches(); c.setIfOption("notch_enabled", false); c.setIfOption("show_notches", false);
        invokeUi(uiObject(s, "signalToolPage5"), "clicked");
        c.setSnrInterval(0.25);
        invokeUi(uiObject(s, "toggleSnrLog"), "clicked");
        require(c.snrLog().value("enabled").toBool(), "SNR CSV did not start");
        c.setActiveVfo(1);
        invokeUi(dialog, "close");
        require(pumpUntil([&] { return c.snrLog().value("count").toInt() >= 3; }, 3000), "SNR logging stopped with the window");
        invokeUi(uiObject(s, "openSignalTools"), "triggered");
        invokeUi(uiObject(s, "signalToolPage5"), "clicked");
        invokeUi(uiObject(s, "toggleSnrLog"), "clicked");
        QFile csv(c.snrLog().value("path").toString());
        require(csv.open(QIODevice::ReadOnly), "SNR CSV was not saved");
        const auto bytes = csv.readAll();
        require(bytes.startsWith("utc,elapsed_s,vfo,frequency_hz,bandwidth_hz,snr_db,valid") && bytes.count('\n') >= 4
                && bytes.contains(",A,") && !bytes.contains(",B,"), "SNR CSV lost its original VFO during a display switch");
        c.setActiveVfo(0); c.setSetting("secondary.enabled", false);
        invokeUi(dialog, "close"); c.setSnrInterval(1);
        return QJsonObject{{"csv_rows", bytes.count('\n')-1}};
    });
    add(250, "measure live 32768-point FFT and waterfall with unlimited refresh", [](UiSmokeState& s) {
        auto& c = *s.controller;
        auto* dialog = uiObject(s, "settingsDialog");
        require(dialog->setProperty("pageIndex", 1), "Cannot select display settings");
        invokeUi(dialog, "open");
        auto* traceRate = uiObject(s, "spectrumRefreshSetting");
        auto* rowRate = uiObject(s, "waterfallRefreshSetting");
        const auto selectRate = [](QObject* slider, double value) {
            require(QMetaObject::invokeMethod(slider, "moved", Qt::DirectConnection, Q_ARG(double, value)),
                    "Cannot change refresh limit in Settings");
        };
        auto* overlap = uiObject(s, "fftOverlapSetting");
        require(overlap->property("value").toDouble() == 0.0, "Default overlap is not zero");
        selectRate(traceRate, 12.0);
        selectRate(rowRate, 24.0);
        const auto* plot = uiObject(s, "receiverSpectrum");
        require(c.settings().value("display.spectrum_rate").toDouble() == 12.0 && c.waterfallRate() == 24.0
                    && near(plot->property("waterfallSeconds").toDouble(), 1024.0 / 24.0),
                "The manual refresh limits did not reach the plot");
        const double unlimited = c.maxManualRefreshRate() + 1.0;
        selectRate(rowRate, unlimited);
        activateCombo(s, "fftSizeSetting", 5);
        invokeUi(dialog, "close");
        require(c.fftSize() == 32768 && c.sampleRate() == 240000.0 && c.waterfallRate() == 0.0
                    && c.settings().value("display.view").toInt() == 0,
                "The live 32768-point combined view could not be configured");
        require(pumpUntil([&] {
                    const double seconds = plot->property("waterfallSeconds").toDouble();
                    return plot->property("frameSize").toInt() == 32768 && seconds > 0
                        && std::abs(1024.0 / seconds - 240000.0 / 32768) < 0.2 && c.fftFps() > 6 && c.fftFps() < 9;
                }, 4500), "Zero overlap did not wait for disjoint full windows in the live receiver");
        const double defaultRows = 1024.0 / plot->property("waterfallSeconds").toDouble();
        invokeUi(dialog, "open");
        selectRate(overlap, 87.5);
        invokeUi(dialog, "close");
        require(pumpUntil([&] {
                    return plot->property("frameSize").toInt() == 32768
                        && plot->property("waterfallSeconds").toDouble() > 0.0 && c.fftFps() >= 40.0;
                }, 3300), "A manual spectrum cap limited the unlimited waterfall");
        const double mixedRateFps = c.fftFps();

        selectRate(traceRate, unlimited);
        require(traceRate->property("valueText").toString() == QStringLiteral("不限")
                    && rowRate->property("valueText").toString() == QStringLiteral("不限")
                    && c.settings().value("display.spectrum_rate").toDouble() == 0.0,
                "Settings did not select unlimited for both displays");
        QElapsedTimer measured;
        measured.start();
        const auto presents = s.renderedFrames.load();
        QEventLoop realtime;
        QTimer::singleShot(1600, &realtime, &QEventLoop::quit);
        realtime.exec();
        const double presentFps = (s.renderedFrames.load() - presents) * 1000.0 / measured.elapsed();
        const double waterfallSeconds = plot->property("waterfallSeconds").toDouble();
        require(c.fftFps() >= 40.0 && presentFps >= 30.0 && waterfallSeconds > 0.0 && waterfallSeconds < 30.0,
                "The full FFT or the unlimited waterfall still updates too slowly");
        return QJsonObject{{"sample_rate", c.sampleRate()}, {"fft_size", c.fftSize()},
                           {"fft_fps", c.fftFps()}, {"present_fps", presentFps},
                           {"default_rows_per_sample_second", defaultRows}, {"mixed_limit_fft_fps", mixedRateFps}, {"waterfall_rows_per_sample_second", 1024.0 / waterfallSeconds}};
    });
    add(250, "select the maximum FFT from the real settings control", [](UiSmokeState& s) {
        auto& c = *s.controller;
        auto* dialog = uiObject(s, "settingsDialog");
        require(dialog->setProperty("pageIndex", 1), "Cannot select display settings");
        invokeUi(dialog, "open");
        activateCombo(s, "displayThemeSetting", 1);
        invokeUi(uiObject(s, "uiAccent-b392fa"), "clicked");
        require(c.setSetting("display.fft_overlap_percent", 0.0), "Cannot restore default FFT overlap");
        activateCombo(s, "fftSizeSetting", uiObject(s, "fftSizeSetting")->property("count").toInt() - 1);
        activateCombo(s, "displayViewSetting", 1);
        invokeUi(dialog, "close");
        require(c.fftSize() == kMaxFftSize && c.setSetting("display.mark_peak", true), "Maximum FFT or peak setting did not apply");
        c.setZoom(1.0);
        return QJsonObject{{"requested_fft", c.fftSize()}, {"frame_seconds", c.fftSize() / c.sampleRate()}};
    });
    add(0, "verify a real maximum-resolution frame and zoom to its peak", [](UiSmokeState& s) {
        const auto* spectrum = uiObject(s, "receiverSpectrum");
        const double offset = spectrum->property("peakOffset").toDouble();
        require(spectrum->property("frameSize").toInt() == kMaxFftSize && spectrum->property("hasPeak").toBool()
                    && std::isfinite(offset) && std::abs(offset) < s.controller->sampleRate() * 0.5,
                "The spectrum did not render a real maximum-resolution FFT and peak");
        s.controller->setZoom(8.0);
        s.controller->setViewOffset(offset);
        s.window->raise();
        s.window->requestActivate();
        s.window->requestUpdate();
        return QJsonObject{{"actual_fft", spectrum->property("frameSize").toInt()}, {"peak_offset_hz", offset}};
    });
    state->steps.back().readyTimeoutMs = 33000;
    state->steps.back().ready = [](UiSmokeState& s) {
        const auto* spectrum = findUiObject(s.window.data(), "receiverSpectrum");
        return spectrum && spectrum->property("frameSize").toInt() == kMaxFftSize;
    };
    add(350, "capture the maximum FFT zoom in Light with a purple accent", [](UiSmokeState& s) {
        const auto* spectrum = uiObject(s, "receiverSpectrum");
        require(spectrum->property("frameSize").toInt() == kMaxFftSize && near(spectrum->property("zoom").toDouble(), 8.0)
                    && uiObject(s, "livePeakMarker")->property("visible").toBool(),
                "Maximum FFT lost the frame or peak on zoom");
        auto result = capture(s, "19-maximum-fft-light.png", 1440, 900, false);
        result.insert("actual_fft", spectrum->property("frameSize").toInt());
        result.insert("peak_offset_hz", spectrum->property("peakOffset").toDouble());
        return result;
    });
    state->steps.back().readyTimeoutMs = 5000;
    state->steps.back().ready = [](UiSmokeState& s) { return s.window->isExposed(); };
    add(0, "save final configuration and verify clean completion", [](UiSmokeState& s) {
        auto& c = *s.controller;
        if (c.recordingIq()) timedUiCall(s, "cleanup IQ recording", [&] { c.toggleIqRecording(); });
        if (c.recordingAudio()) timedUiCall(s, "cleanup audio recording", [&] { c.toggleAudioRecording(); });
        c.saveNow();
        c.stop();
        const QSet<QString> expectedCaptures{
            "01-main.png", "02-narrow.png", "03-zoom-peak.png", "04-wav-playback.png", "05-wfm.png", "06-hardware.png",
            "07-final.png", "08-settings-scaled.png", "09-rtl-tcp.png", "10-rtl-tcp-receive.png",
            "11-spectrum-single-color.png", "12-iq-processing-playback.png",
            "14-rfspace.png", "16-display-settings.png", "17-display-preview.png", "18-frequency-manager.png", "19-maximum-fft-light.png", "20-signal-tools-mpx.png", "21-hf-overview.png", "22-demo-retuned.png",
#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
            "13-hardware-capabilities.png", "15-airspy.png"
#endif
        };
        QSet<QString> actualCaptures;
        for (const auto& capture : s.captures) actualCaptures.insert(capture.toObject().value("file").toString());
        require(actualCaptures == expectedCaptures && s.captures.size() == expectedCaptures.size(),
                "One or more required screenshots are missing or duplicated");
        if (s.unexpectedErrors != 0) {
            throw CheckFailure("Unexpected application errors occurred during the smoke test",
                               {{"unexpected_errors", s.unexpectedErrors}, {"application_messages", s.errors}});
        }
        return QJsonObject{{"capture_count", s.captures.size()}, {"unexpected_errors", s.unexpectedErrors},
                           {"elapsed_ms", static_cast<double>(s.elapsed.elapsed())}};
    });
    scheduleNext(state);
}

} // namespace sdrx
