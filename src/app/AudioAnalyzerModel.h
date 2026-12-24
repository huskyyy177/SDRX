#pragma once

#include "analysis/AnalysisEngine.h"
#include "audio/TapRecorder.h"
#include "audio/AnalysisInput.h"
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <deque>

namespace sdrx {

// One model per receiver window. Only small readouts cross the QML boundary.
// Plots read the immutable frame and a bounded, shared history on scene sync.
class AudioAnalyzerModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY stateChanged)
    Q_PROPERTY(bool frozen READ frozen WRITE setFrozen NOTIFY stateChanged)
    Q_PROPERTY(bool collecting READ collecting NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap values READ values NOTIFY frameChanged)
    Q_PROPERTY(int historyCount READ historyCount NOTIFY frameChanged)
    Q_PROPERTY(int historyIndex READ historyIndex WRITE setHistoryIndex NOTIFY frameChanged)
    Q_PROPERTY(bool reviewing READ reviewing NOTIFY frameChanged)
    Q_PROPERTY(double historyAge READ historyAge NOTIFY frameChanged)
    Q_PROPERTY(double clipSeconds READ clipSeconds NOTIFY frameChanged)
    Q_PROPERTY(bool saving READ saving NOTIFY savingChanged)
    Q_PROPERTY(QVariantMap capture READ capture NOTIFY captureChanged)
    Q_PROPERTY(double lowHz READ lowHz NOTIFY viewChanged)
    Q_PROPERTY(double highHz READ highHz NOTIFY viewChanged)
    Q_PROPERTY(QVariantList markers READ markers NOTIFY frameChanged)
    Q_PROPERTY(QVariantMap input READ input NOTIFY inputChanged)
    Q_PROPERTY(QVariantList inputDevices READ inputDevices NOTIFY devicesChanged)
    Q_PROPERTY(double sampleRate READ sampleRate NOTIFY inputChanged)
public:
    using History = std::deque<std::shared_ptr<const audio::Line>>;
    explicit AudioAnalyzerModel(QObject* parent);
    ~AudioAnalyzerModel() override;
    QVariantMap input() const;
    double sampleRate() const {return settings_.sampleRate;}
    QVariantList inputDevices() const {return devices_;}
    Q_INVOKABLE void listInputs(bool loopback);
    Q_INVOKABLE QString selectInput(const QVariantMap& options);
    Q_INVOKABLE void seekInput(double seconds);
    Q_INVOKABLE bool exportImpulse(const QUrl& path) const;
    std::shared_ptr<audio::AudioStream> stream() const { return stream_; }
    std::shared_ptr<audio::AudioStream> captureStream() const { return recorder_.stream(); }
    const audio::Settings& settings() const { return settings_; }
    const audio::Frame* frame() const { return frame_.get(); }
    const History& history() const { return frozen_ ? frozenHistory_ : history_; }
    const std::vector<float>& spectrum() const;
    const std::vector<float>& referenceSpectrum() const;
    bool active() const { return active_; }
    bool frozen() const { return frozen_; }
    bool collecting() const { return timer_.isActive(); }
    void setActive(bool active);
    void setRunning(bool running);
    void setFrozen(bool frozen);
    void setHistoryIndex(int index);
    int historyCount() const { return int(history().size()); }
    int historyIndex() const { return historyIndex_; }
    bool reviewing() const { return reviewing_; }
    double historyAge() const;
    double clipSeconds() const;
    bool saving() const { return saving_; }
    QVariantMap capture() const;
    double lowHz() const { return lowHz_; }
    double highHz() const { return highHz_; }
    double rowSeconds() const;
    QVariantList markers() const;
    QVariantMap values() const;
    Q_INVOKABLE void configure(const QVariantMap& options);
    Q_INVOKABLE void zoom(double position, double factor);
    Q_INVOKABLE void pin(double hz);
    Q_INVOKABLE void clearMarkers();
    Q_INVOKABLE void leaveReview();
    Q_INVOKABLE void clearHold() { activeWorker().clearHold(); }
    Q_INVOKABLE void reset();
    Q_INVOKABLE bool exportSpectrum(const QUrl& path) const;
    Q_INVOKABLE bool exportClip(const QUrl& path, int seconds, int rate);
    Q_INVOKABLE bool startCapture(const QUrl& path);
    Q_INVOKABLE void stopCapture();

signals:
    void stateChanged();
    void frameChanged();
    void viewChanged();
    void inputChanged();
    void devicesChanged();
    void savingChanged();
    void clipFinished(const QString& error);
    void captureChanged();
    void captureFinished(const QString& path, const QString& error, int boundary, double clipped);

private:
    void poll();
    void pollCapture();
    std::shared_ptr<audio::AudioStream> stream_ = std::make_shared<audio::AudioStream>();
    audio::AnalysisWorker worker_{stream_};
    std::shared_ptr<audio::AudioStream> externalStream_=std::make_shared<audio::AudioStream>();
    audio::AnalysisWorker externalWorker_{externalStream_};
    audio::AnalysisWorker& activeWorker() {return external_ ? externalWorker_ : worker_;}
    std::unique_ptr<AnalysisInput> external_;
    AnalysisInputOptions::Kind kind_=AnalysisInputOptions::Kind::Receiver;
    QVariantMap sourceOptions_,lastOptions_;
    QVariantList devices_;
    QString sourceLabel_;
    unsigned deviceRequest_=0;
    bool inputChanged_=false,ended_=false;
    QElapsedTimer positionTimer_;
    TapRecorder recorder_;
    audio::Selection captureSelection_;
    QTimer captureTimer_;
    audio::Settings settings_;
    audio::FramePtr frame_, live_;
    QTimer timer_;
    QElapsedTimer age_;
    History history_, frozenHistory_;
    std::vector<double> markers_;
    double lowHz_ = 0, highHz_ = kAudioSampleRate/2;
    bool active_ = false, running_ = false, frozen_ = false, stale_ = false;
    bool saving_ = false, reviewing_ = false;
    int historyIndex_ = 0;
    std::uint64_t dropped_ = 0, gaps_ = 0, skipped_ = 0;
    audio::Boundary boundary_ = audio::Boundary::None;
    QString error_;
};

} // namespace sdrx
