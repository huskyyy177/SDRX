#include "app/AudioAnalyzerModel.h"
#include "app/UiText.h"
#include "audio/AudioClip.h"
#include "core/Vfo.h"
#include <QFutureWatcher>
#include <QFileInfo>
#include <QSaveFile>
#include <QTextStream>
#include <QtConcurrentRun>
#include <algorithm>
#include <bit>
#include <cmath>

namespace sdrx {
using namespace audio;
using Kind=AnalysisInputOptions::Kind;
using Pair=AnalysisInputOptions::Pair;

AudioAnalyzerModel::AudioAnalyzerModel(QObject* parent) : QObject(parent) {
    timer_.setInterval(33);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, &AudioAnalyzerModel::poll);
    captureTimer_.setInterval(150);
    connect(&captureTimer_, &QTimer::timeout, this, &AudioAnalyzerModel::pollCapture);
}

AudioAnalyzerModel::~AudioAnalyzerModel() {
    if (external_) external_->stop();
}

QVariantMap AudioAnalyzerModel::input() const {
    const auto paired=external_ ? external_->options().pair : Pair::Stereo;
    return {{"kind",int(kind_)},{"label",sourceLabel_},{"pair",int(paired)},
        {"wave",sourceOptions_.value("wave",0).toInt()},{"options",sourceOptions_},
        {"channels",external_ ? int(external_->channels()) : 2},{"rate",settings_.sampleRate},
        {"position",external_ ? external_->position() : 0.},{"duration",external_ ? external_->duration() : 0.},
        {"ended",ended_},{"error",error_}};
}

void AudioAnalyzerModel::listInputs(bool loopback) {
    const auto version=++deviceRequest_;
    auto* job=new QFutureWatcher<QVariantList>(this);
    devices_.clear();
    emit devicesChanged();
    connect(job,&QFutureWatcher<QVariantList>::finished,this,[this,job,version] {
        job->deleteLater();
        if (version!=deviceRequest_) return;
        devices_=job->result();
        emit devicesChanged();
    });
    job->setFuture(QtConcurrent::run([loopback] {
        QVariantList rows;
        for (auto& device:AnalysisInput::devices(loopback))
            rows.append(QVariantMap{{"name",QString::fromStdString(device.name)},{"id",QString::fromStdString(device.id)}});
        return rows;
    }));
}

QString AudioAnalyzerModel::selectInput(const QVariantMap& options) {
    if (recorder_.state()!=TapRecorder::State::Idle && options.value("kind").toInt()!=0)
        return uiText("请先结束连续录音");
    const auto kind=Kind(options.value("kind").toInt());
    AnalysisInputOptions source;
    source.kind=kind;
    source.rate=options.value("rate",48000).toUInt();
    source.pair=Pair(options.value("pair").toInt());
    source.port=options.value("port",7356).toUInt();
    source.device=options.value("device").toString().toStdString();
    source.allowLan=options.value("lan").toBool();
    source.pcm16=options.value("pcm16").toBool();
    source.exclusive=options.value("exclusive").toBool() && kind==Kind::Capture;
    source.left=options.value("left",0).toUInt();
    source.right=options.value("right",1).toUInt();
    source.loop=options.value("loop").toBool();
    if (kind<Kind::Receiver || kind>Kind::Reference || source.pair<Pair::Stereo ||
        source.pair>Pair::Original || source.rate<8000 || source.rate>192000) return uiText("无效的分析输入参数");
    QString label;
    if (kind==Kind::File) {
        const auto url=options.value("file").toUrl();
        const QFileInfo info(url.toLocalFile());
        if (!url.isLocalFile() || !info.isFile() ||
            (info.suffix().toLower()!="wav" && info.suffix().toLower()!="flac")) return uiText("请选择 WAV 或 FLAC 音频文件");
        source.file=std::filesystem::path(url.toLocalFile().toStdU16String());
        label=info.fileName();
    } else if (kind==Kind::Udp) label=QStringLiteral("UDP %1").arg(source.port);
    else if (kind==Kind::Capture) label=source.exclusive ? QStringLiteral("WASAPI Exclusive") : uiText("声卡输入");
    else if (kind==Kind::Loopback) label=uiText("系统回环");
    else if (kind==Kind::Reference) label=uiText("内部参考");
    const auto previousKind=kind_;
    const auto previousLabel=sourceLabel_;
    const auto previousOptions=sourceOptions_;
    // Opening a second handle to an endpoint held in exclusive mode fails
    // even when only the channel routing has changed. Close it first.
    const bool reopen=kind_==Kind::Capture && kind==Kind::Capture && external_ &&
        (external_->options().exclusive || source.exclusive);
    const auto previousDevice=reopen ? external_->options() : AnalysisInputOptions{};
    if (reopen) {
        timer_.stop();
        external_.reset();
        externalWorker_.stop();
    }
    std::unique_ptr<AnalysisInput> candidate,previous;
    const auto restore=[&](const QString& message) -> QString {
        external_.reset();
        try {
            external_=reopen ? std::make_unique<AnalysisInput>(previousDevice) : std::move(previous);
            kind_=previousKind;
            sourceOptions_=previousOptions;
            sourceLabel_=previousLabel;
        } catch (const std::exception&) {
            // The previous endpoint may have been unplugged.
            kind_=Kind::Receiver;
            sourceOptions_.clear();
            sourceLabel_.clear();
        }
        inputChanged_=true;
        configure(lastOptions_);
        if (kind_!=previousKind || !error_.isEmpty())
            return message+uiText(" · 原输入已不可用");
        return message;
    };
    try {
        if (kind!=Kind::Receiver && kind!=Kind::Reference) candidate=std::make_unique<AnalysisInput>(source);
    } catch (const std::exception& e) {
        auto message=uiText("无法打开分析输入 · %1").arg(QString::fromUtf8(e.what()));
        return reopen ? restore(message) : message;
    }
    if (external_) external_->stop();
    activeWorker().stop();
    previous=std::move(external_);
    kind_=kind;
    sourceOptions_=options;
    sourceLabel_=label;
    external_=std::move(candidate);
    inputChanged_=true;
    configure(lastOptions_);
    // UDP bind and device start happen after the worker subscribes.
    // Keep the previous decoder (including its cursor) until both succeed.
    if (!error_.isEmpty()) return restore(uiText("无法打开分析输入 · %1").arg(error_));
    return {};
}

void AudioAnalyzerModel::seekInput(double seconds) {
    if (!external_ || kind_!=Kind::File || !std::isfinite(seconds)) return;
    external_->stop();
    if (!external_->seek(seconds)) {
        timer_.stop();
        activeWorker().stop();
        error_=uiText("无法移动到指定音频位置");
        emit stateChanged();
        emit frameChanged();
        emit inputChanged();
        return;
    }
    reset();
}

void AudioAnalyzerModel::setActive(bool active) {
    if (active == active_) return;
    active_ = active;
    reset();
}

void AudioAnalyzerModel::setRunning(bool running) {
    if (running_ == running) return;
    running_ = running;
    if (!running_) stopCapture();
    if (!active_ || settings_.generator.enabled || external_) return;
    if (running_ || !frozen_) {
        reset();
        return;
    }
    // Keep an explicitly frozen snapshot available for inspection or export
    // after stop. Forget the live buffer and never join two receive sessions.
    timer_.stop();
    worker_.stop();
    history_.clear();
    live_.reset();
    emit stateChanged();
    emit frameChanged();
}

void AudioAnalyzerModel::reset() {
    timer_.stop();
    if (external_) external_->stop();
    activeWorker().stop();
    ended_=false;
    frozen_ = stale_ = reviewing_ = false;
    historyIndex_ = 0;
    history_.clear();
    frozenHistory_.clear();
    frame_.reset();
    live_.reset();
    dropped_ = gaps_ = skipped_ = 0;
    boundary_ = Boundary::None;
    error_.clear();
    if (active_ && (running_ || settings_.generator.enabled || external_)) {
        try {
            activeWorker().start(settings_);
            if (external_) external_->start(externalStream_);
            age_.start();
            positionTimer_.start();
            timer_.start();
        } catch (const std::exception& e) {
            if (external_) external_->stop();
            activeWorker().stop();
            error_ = QString::fromUtf8(e.what());
        }
    }
    emit stateChanged();
    emit frameChanged();
    emit inputChanged();
}

void AudioAnalyzerModel::configure(const QVariantMap& options) {
    auto s = settings_;
    lastOptions_=options;
    s.sampleRate=external_ ? external_->rate() : kind_==Kind::Reference ? sourceOptions_.value("rate",48000).toUInt() : 48000;
    s.autoAlign=options.value("autoAlign",s.autoAlign).toBool();
    const auto value = [&](const char* key, int fallback, int low, int high) {
        return std::clamp(options.value(key, fallback).toInt(), low, high);
    };
    s.input.channel = unsigned(value("vfo", int(s.input.channel), 0, kMaxVfos-1));
    s.input.signal = Tap(value("signal", int(s.input.signal), 1, 4));
    s.input.reference = Tap(value("reference", int(s.input.reference), 0, 4));
    if (s.input.reference == s.input.signal) s.input.reference = Tap::Off;
    s.component = Component(value("component", int(s.component), 0, 3));
    s.fftSize = std::bit_floor(unsigned(value("fft", int(s.fftSize), 512, 16384)));
    s.averages = unsigned(value("averages", int(s.averages), 1, 32));
    s.window = WindowType(value("window", int(s.window), 0, 6));
    s.density = options.value("density", s.density).toBool();
    const int maxHz = int(s.sampleRate/2)-1;
    s.testHz = value("testHz", int(s.testHz), 0, std::min(maxHz,9900));
    s.imdFirstHz=value("imdFirst",0,0,maxHz);
    s.imdSecondHz=value("imdSecond",0,0,maxHz);
    s.trace = Trace(value("trace", int(s.trace), 0, 3));
    s.retainAudio = options.value("retainAudio", s.retainAudio).toBool();
    s.filter.mode = FilterMode(value("filter",int(s.filter.mode),0,4));
    const bool band=s.filter.mode==FilterMode::BandPass;
    s.filter.lowpassHz = value("filterHigh",int(s.filter.lowpassHz),band ? 21 : 20,maxHz);
    s.filter.highpassHz = value("filterLow",int(s.filter.highpassHz),20,band ? int(s.filter.lowpassHz)-1 : maxHz);
    s.filter.notchHz = value("filterNotch",int(s.filter.notchHz),20,maxHz);
    s.filter.widthHz = value("filterWidth",int(s.filter.widthHz),5,std::min(4000,maxHz));
    s.generator.kind=Excitation::Sine;
    s.generator.enabled = kind_==Kind::Receiver && options.value("generator",false).toBool() && s.testHz >= 20;
    s.generator.levelDb = value("generatorDb",int(s.generator.levelDb),-60,-3);
    s.generator.noiseDb = value("noiseDb",int(s.generator.noiseDb),-120,-40);
    s.generator.harmonicPercent = std::clamp(options.value("harmonicPercent",s.generator.harmonicPercent).toDouble(),0.,5.);
    s.referenceOnLeft=external_ && external_->options().pair==Pair::RightVsLeft;
    if (external_) {
        s.input={Tap::Gain,external_->options().pair==Pair::Stereo ? Tap::Off : Tap::Demodulated,0};
        if (s.referenceOnLeft) s.component=Component::Right;
    } else if (kind_==Kind::Reference) {
        auto& g=s.generator;
        g.enabled=true;
        g.kind=Excitation(sourceOptions_.value("wave",0).toInt());
        g.firstHz=sourceOptions_.value("first",1000).toDouble();
        g.lastHz=sourceOptions_.value("last",7000).toDouble();
        g.seconds=sourceOptions_.value("seconds",5).toDouble();
        g.levelDb=sourceOptions_.value("level",-12).toDouble();
        g.harmonicPercent=0;
        g.noiseDb=-120;
        s.input={Tap::Gain,Tap::Demodulated,0};
        s.component=Component::Left;
        s.testHz=g.kind==Excitation::Sine ? g.firstHz : 0;
        s.imdFirstHz=g.kind==Excitation::TwoTone ? g.firstHz : 0;
        s.imdSecondHz=g.kind==Excitation::TwoTone ? g.lastHz : 0;
        s.retainAudio=false;
    } else if (s.generator.enabled) {
        s.input.reference = Tap::Off;
        s.component = Component::Left;
        s.retainAudio = false;
    }
    if (s.testHz>0 || s.imdFirstHz || s.imdSecondHz) s.filter.mode = FilterMode::Off;
    if (s == settings_ && !inputChanged_) return;
    if (inputChanged_ || s.sampleRate!=settings_.sampleRate) {
        inputChanged_=false;
        markers_.clear(); lowHz_=0; highHz_=s.sampleRate*.5;
        emit viewChanged();
    }
    settings_ = s;
    reset();
}

double AudioAnalyzerModel::rowSeconds() const {
    return settings_.lineHop()/sampleRate();
}

void AudioAnalyzerModel::poll() {
    auto update = activeWorker().take();
    if (external_ && !ended_ && positionTimer_.elapsed()>=100) {
        ended_=external_->ended();
        if (ended_) {
            auto error=external_->error();
            if (!error.empty()) update.error=error;
        }
        positionTimer_.restart();
        if (kind_==Kind::File) emit inputChanged();
    }
    if (!update.error.empty()) {
        error_ = QString::fromStdString(update.error);
        timer_.stop();
        if (external_) external_->stop();
        activeWorker().stop();
        emit stateChanged();
        emit inputChanged();
        emit frameChanged();
        return;
    }
    const bool lost = dropped_ != update.dropped;
    dropped_ = update.dropped;
    gaps_ = update.gaps;
    skipped_ = update.skippedLines;
    boundary_ = update.lastBoundary;
    if (update.changed) {
        age_.restart();
        stale_ = false;
        live_ = update.latest;
        for (auto& row : update.lines) {
            if (row.boundary == Boundary::Restart) history_.clear();
            else history_.push_front(std::make_shared<Line>(std::move(row)));
        }
        const auto limit = std::size_t(std::ceil(45./rowSeconds()));
        while (history_.size() > limit) history_.pop_back();
    } else if (!ended_ && age_.elapsed() > std::max(1200.,2500.*rowSeconds()) && live_) {
        live_.reset();
        stale_ = true;
    } else if (!lost) return;
    if (!frozen_) {
        frame_ = live_;
        emit frameChanged();
    }
}

void AudioAnalyzerModel::setFrozen(bool freeze) {
    if (freeze == frozen_ || (freeze && !frame_)) return;
    frozen_ = freeze;
    reviewing_ = false;
    historyIndex_ = 0;
    if (freeze) frozenHistory_ = history_;
    else {
        frozenHistory_.clear();
        frame_ = live_;
    }
    emit stateChanged();
    emit frameChanged();
}

void AudioAnalyzerModel::setHistoryIndex(int index) {
    if (!frozen_) setFrozen(true);
    if (!frozen_ || history().empty()) return;
    index = std::clamp(index, 0, std::max(0, historyCount()-1));
    if (reviewing_ && index == historyIndex_) return;
    reviewing_ = true;
    historyIndex_ = index;
    emit frameChanged();
}

void AudioAnalyzerModel::leaveReview() {
    if (!reviewing_) return;
    reviewing_ = false;
    historyIndex_ = 0;
    emit frameChanged();
}

double AudioAnalyzerModel::historyAge() const {
    if (!historyIndex_ || history().empty()) return 0;
    return double(history().front()->end-history()[historyIndex_]->end)/sampleRate();
}

QVariantMap AudioAnalyzerModel::capture() const {
    const auto state = recorder_.state();
    return {{"busy",state != TapRecorder::State::Idle}, {"recording",state == TapRecorder::State::Recording},
            {"seconds",double(recorder_.frames())/kAudioSampleRate}, {"tap",int(captureSelection_.signal)},
            {"vfo",QString(QChar('A'+int(captureSelection_.channel)))}};
}

bool AudioAnalyzerModel::startCapture(const QUrl& path) {
    const auto name = path.toLocalFile();
    const bool flac = name.endsWith(".flac",Qt::CaseInsensitive);
    if (!active_ || !running_ || !live_ || frozen_ || settings_.generator.enabled || external_ ||
        (!flac && !name.endsWith(".wav",Qt::CaseInsensitive))) return false;
    auto file = std::filesystem::path(name.toStdU16String());
    file.make_preferred();
    if (!recorder_.start(file,flac,settings_.input)) return false;
    captureSelection_ = settings_.input;
    captureTimer_.start();
    emit captureChanged();
    return true;
}

void AudioAnalyzerModel::stopCapture() {
    if (recorder_.state() != TapRecorder::State::Recording) return;
    recorder_.stop();
    emit captureChanged();
}

void AudioAnalyzerModel::pollCapture() {
    if (recorder_.state() == TapRecorder::State::Done) {
        captureTimer_.stop();
        const auto result = recorder_.take();
        emit captureFinished(QString::fromStdU16String(result.file.u16string()),QString::fromStdString(result.error),
                             int(result.endedBy),double(result.clipped));
    }
    emit captureChanged();
}

double AudioAnalyzerModel::clipSeconds() const {
    if (!settings_.retainAudio || !frame_) return 0.;
    std::size_t frames = 0;
    for (int i = historyIndex_; i < historyCount() && !history()[i]->pcm.empty(); ++i)
        frames += history()[i]->pcm.size();
    return std::min(45., double(frames)/sampleRate());
}

bool AudioAnalyzerModel::exportClip(const QUrl& path, int seconds, int rate) {
    const auto file = path.toLocalFile();
    const bool flac = file.endsWith(".flac", Qt::CaseInsensitive);
    if (saving_ || (!flac && !file.endsWith(".wav", Qt::CaseInsensitive)) ||
        seconds < 1 || seconds > 45 || rate < 8000 || rate > 192000 || clipSeconds() <= 0.) return false;
    // Keep only this contiguous selection alive while the file worker runs.
    // A red boundary row has no PCM. Never splice across it.
    const auto inputRate=settings_.sampleRate;
    const auto limit = std::size_t(seconds)*inputRate;
    History selected;
    std::size_t frames = 0;
    for (int i = historyIndex_; i < historyCount() && frames < limit; ++i) {
        const auto& row = history()[i];
        if (row->pcm.empty()) break;
        selected.push_front(row);
        frames += row->pcm.size();
    }
    if (!frames) return false;
    saving_ = true;
    emit savingChanged();
    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher,&QFutureWatcher<QString>::finished,this,[this,watcher] {
        const auto error = watcher->result();
        watcher->deleteLater();
        saving_ = false;
        emit savingChanged();
        emit clipFinished(error);
    });
    watcher->setFuture(QtConcurrent::run([file,rate,inputRate,flac,frames,limit,selected=std::move(selected)]() -> QString {
        try {
            std::vector<Stereo> samples;
            samples.reserve(frames);
            for (const auto& row : selected) samples.insert(samples.end(),row->pcm.begin(),row->pcm.end());
            const auto data = encodeAudioClip(std::span(samples).last(std::min(frames,limit)), unsigned(rate), flac,inputRate);
            QSaveFile out(file);
            if (!out.open(QIODevice::WriteOnly) ||
                out.write(reinterpret_cast<const char*>(data.data()),qint64(data.size())) != qint64(data.size()) ||
                !out.commit()) return out.errorString();
            return {};
        } catch (const std::exception& e) {
            return uiText("音频导出失败 · %1").arg(QString::fromUtf8(e.what()));
        }
    }));
    return true;
}

const std::vector<float>& AudioAnalyzerModel::spectrum() const {
    static const std::vector<float> empty;
    if (reviewing_) return history()[historyIndex_]->bins;
    return frame_ ? frame_->spectrum : empty;
}

const std::vector<float>& AudioAnalyzerModel::referenceSpectrum() const {
    static const std::vector<float> empty;
    if (reviewing_) return history()[historyIndex_]->reference;
    return frame_ ? frame_->reference : empty;
}

void AudioAnalyzerModel::zoom(double position, double factor) {
    const double limit = sampleRate()/2;
    if (!std::isfinite(position) || !std::isfinite(factor)) return;
    position = std::clamp(position, 0., 1.);
    const auto old = highHz_-lowHz_;
    const auto width = factor <= 0 ? limit :
        std::clamp(old*factor, std::max(100., 12*sampleRate()/settings_.fftSize), limit);
    lowHz_ = std::clamp(lowHz_+position*(old-width), 0., limit-width);
    highHz_ = lowHz_+width;
    emit viewChanged();
}

void AudioAnalyzerModel::pin(double hz) {
    if (!std::isfinite(hz) || hz < 0 || hz > sampleRate()/2) return;
    if (markers_.size() == 2) markers_.clear();
    markers_.push_back(hz);
    emit frameChanged();
}

void AudioAnalyzerModel::clearMarkers() {
    markers_.clear();
    emit frameChanged();
}

QVariantList AudioAnalyzerModel::markers() const {
    QVariantList list;
    const auto& bins = spectrum();
    const auto& ref = referenceSpectrum();
    for (double hz : markers_) {
        const auto k = std::size_t(std::lround(hz*settings_.fftSize/sampleRate()));
        const auto db = k < bins.size() ? bins[k] : missing;
        const auto delta = k < ref.size() && db > -250 && ref[k] > -250 ? db-ref[k] : missing;
        list.append(QVariantMap{{"hz",hz}, {"db",db}, {"delta",delta}});
    }
    return list;
}

QVariantMap AudioAnalyzerModel::values() const {
    QVariantMap map{
        {"ready", bool(frame_)}, {"stale", stale_ && !frozen_}, {"error", error_},
        {"boundary", int(boundary_)}, {"dropped", double(dropped_)}, {"gaps", double(gaps_)},
        {"skipped", double(skipped_)}, {"emptySlice", reviewing_ && spectrum().empty()}
    };
    if (!frame_) return map;
    const auto& f = *frame_;
    const auto& t = f.tone;
    const auto monitor = reviewing_ ? history()[historyIndex_]->monitorRoute : f.monitorRoute;
    map.insert("monitor", monitor == -1 ? QStringLiteral("mix") : QString::fromStdString(vfoName(monitor)));
    map.insert(QVariantMap{
        {"end",double(f.end)}, {"binHz", f.binHz}, {"enbw", f.enbwHz}, {"averages", f.averages},
        {"delay", f.appliedDelay}, {"relativeDb", f.relativeDb}, {"peakHz", f.peakHz}, {"peakDb", f.peakDb},
        {"autoAligned",f.autoAligned},{"delayConfidence",f.delayConfidence},{"hasImpulse",!f.impulse.empty()},
        {"floor", f.floorDbHz}, {"overload", f.overloaded}, {"clip", f.levels.clipped},
        {"rmsL",f.levels.left.rmsDb}, {"rmsR",f.levels.right.rmsDb},
        {"peakL",f.levels.left.peakDb}, {"peakR",f.levels.right.peakDb},
        {"ppL",f.levels.left.peakToPeak}, {"ppR",f.levels.right.peakToPeak},
        {"rms",f.levels.selected.rmsDb}, {"peak",f.levels.selected.peakDb},
        {"correlation",f.levels.correlation}, {"balance",f.levels.balanceDb},
        {"momentary",f.loudness.momentary}, {"shortTerm",f.loudness.shortTerm},
        {"integrated",f.loudness.integrated}, {"toneState",int(t.state)},
        {"truePeak",f.loudness.truePeakDb},{"lra",f.loudness.rangeLu},
        {"toneHz",t.frequencyHz}, {"snr",t.snrDb}, {"sinad",t.sinadDb},
        {"thd",t.thdPercent}, {"thdn",t.thdnPercent}, {"harmonic",t.lastHarmonic}
    });
    QVariantList harmonics;
    if (t.state==ToneState::Locked) for (unsigned i=2;i<=t.lastHarmonic;++i) harmonics<<t.harmonicsDbc[i-2];
    map["harmonics"]=harmonics;
    const auto& im=f.intermod;
    map["imdState"]=int(im.state);
    if (im.state==measurement::Intermodulation::State::Measured) {
        map["imdFirst"]=im.first.hz;
        map["imdSecond"]=im.second.hz;
        map["imdLower"]=im.lowerDbc;
        map["imdUpper"]=im.upperDbc;
        map["imdPercent"]=im.imdPercent;
    }
    return map;
}

bool AudioAnalyzerModel::exportImpulse(const QUrl& path) const {
    if (!frame_ || frame_->impulse.empty() || !path.isLocalFile()) return false;
    QSaveFile file(path.toLocalFile());
    if (!file.open(QIODevice::WriteOnly|QIODevice::Text)) return false;
    QTextStream out(&file);
    out.setRealNumberPrecision(12);
    out<<"lag_frames,lag_ms,impulse,compensated_frames,sample_rate_hz\n";
    const auto& ir=frame_->impulse;
    for (int i=0;i<int(ir.size());++i) {
        const auto lag=i-int(ir.size()/2);
        out<<lag<<','<<1000.*lag/sampleRate()<<','<<ir[i]<<','<<frame_->appliedDelay<<','<<settings_.sampleRate<<'\n';
    }
    out.flush();
    return out.status()==QTextStream::Ok && file.commit();
}

bool AudioAnalyzerModel::exportSpectrum(const QUrl& path) const {
    const auto& bins = spectrum();
    if (!frame_ || bins.empty() || !path.isLocalFile()) return false;
    QSaveFile file(path.toLocalFile());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream out(&file);
    out.setRealNumberPrecision(10);
    const auto end = reviewing_ ? history()[historyIndex_]->end : frame_->end;
    const auto units = settings_.density ? "dBFS_per_Hz" : "dBFS";
    const auto monitor = reviewing_ ? history()[historyIndex_]->monitorRoute : frame_->monitorRoute;
    const auto vfo = settings_.input.signal == Tap::Monitor ?
        (monitor == -1 ? QStringLiteral("mix") : QString::fromStdString(vfoName(monitor))) :
        QString::fromStdString(vfoName(int(settings_.input.channel)));
    out << "end_frame,tap,vfo,component,window,averages,frequency_Hz,signal_" << units;
    const auto& reference = referenceSpectrum();
    const bool paired = !reference.empty();
    const bool response = !reviewing_ && !frame_->phaseDeg.empty();
    if (paired) out << ",reference_tap,reference_" << units;
    if (!reviewing_) out << ",hold_" << units;
    if (response) out << ",H1_gain_dB,H1_phase_deg,coherence,group_delay_ms";
    if (paired) out << ",delay_frames";
    if (settings_.filter.mode!=FilterMode::Off) out << ",analysis_filter,highpass_Hz,lowpass_Hz,notch_Hz,notch_width_Hz";
    out << '\n';
    for (std::size_t k = 0; k < bins.size(); ++k) {
        out << qulonglong(end) << ',';
        if (settings_.generator.enabled) out << "internal,,";
        else if (external_) out << (kind_==Kind::File ? "file" : kind_==Kind::Udp ? "udp" : kind_==Kind::Loopback ? "loopback" : "capture") << ",,";
        else out << char('A'+int(settings_.input.signal)-1) << ',' << vfo << ',';
        out << "LRMS"[int(settings_.component)] << ','
            << windowName(settings_.window) << ',' << (reviewing_ ? 1u : frame_->averages) << ','
            << k*frame_->binHz << ',' << bins[k];
        if (paired) {
            out << ',';
            if (external_) out << (external_->options().pair==Pair::RightVsLeft ? "left" : "original");
            else if (settings_.generator.enabled) out<<"original";
            else out << char('A'+int(settings_.input.reference)-1);
            out << ',' << reference[k];
        }
        if (!reviewing_) out << ',' << frame_->hold[k];
        if (response) {
            for (float value : {frame_->auxiliary[k],frame_->phaseDeg[k],frame_->coherence[k],frame_->groupDelayMs[k]}) {
                out << ',';
                if (std::isfinite(value)) out << value;
            }
        }
        if (paired) out << ',' << (reviewing_ ? history()[historyIndex_]->appliedDelay : frame_->appliedDelay);
        const auto& filter=settings_.filter;
        if (filter.mode!=FilterMode::Off) {
            static constexpr const char* names[] = {"off","lowpass","highpass","bandpass","notch"};
            out << ',' << names[int(filter.mode)] << ',';
            if (filter.mode==FilterMode::HighPass || filter.mode==FilterMode::BandPass) out << filter.highpassHz;
            out << ',';
            if (filter.mode==FilterMode::LowPass || filter.mode==FilterMode::BandPass) out << filter.lowpassHz;
            out << ',';
            if (filter.mode==FilterMode::Notch) out << filter.notchHz;
            out << ',';
            if (filter.mode==FilterMode::Notch) out << filter.widthHz;
        }
        out << '\n';
    }
    out.flush();
    return out.status() == QTextStream::Ok && file.commit();
}

} // namespace sdrx
