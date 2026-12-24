#pragma once

#include "analysis/Measurements.h"
#include "analysis/MeasurementFilter.h"
#include "analysis/ToneFit.h"
#include "dsp/DspUtil.h"
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace sdrx::audio {

enum class Trace { Spectrum, Autocorrelation, Cepstrum, Transfer };
enum class Excitation { Sine, LogSweep, TwoTone, MultiTone, Mls, White, Pink };
// Synthetic numeric reference for exercising the meters without a receiver.
// It exists only on the analyzer worker, with no route to playback or recording.
struct ReferenceSignal {
    bool enabled = false;
    double levelDb = -12.;
    double harmonicPercent = 1.;
    double noiseDb = -80.;
    Excitation kind = Excitation::Sine;
    double firstHz = 1000., lastHz = 7000., seconds = 5.;
    bool operator==(const ReferenceSignal&) const = default;
};
struct Settings {
    Selection input;
    std::size_t fftSize = 4096;
    WindowType window = WindowType::Hann;
    unsigned averages = 8; // Exact sliding Welch mean, 50% overlap.
    Component component = Component::Left;
    bool density = false;
    double testHz = 0; // Zero disables single-tone measurements.
    Trace trace = Trace::Spectrum;
    bool retainAudio = false; // Opt-in contiguous replay ending at a selected STFT row
    ReferenceSignal generator;
    FilterSettings filter;
    unsigned sampleRate = 48000;
    bool autoAlign = false;
    // For a split stereo measurement use R as y and the aligned reference
    // as L in the scope, meters and retained PCM.
    bool referenceOnLeft = false;
    double imdFirstHz=0,imdSecondHz=0;
    // Each line consumes an integer number of hops, even at 44.1/96/192 kHz.
    std::size_t lineHop() const {
        const auto hop=fftSize/2;
        return hop ? hop*std::max<std::size_t>(1,(sampleRate+48*hop-1)/(48*hop)) : 0;
    }
    bool operator==(const Settings&) const = default;
};

struct Frame {
    std::uint64_t end = 0; // Exclusive PCM frame index in this subscription
    unsigned averages = 0;
    int delay = 0;
    double appliedDelay=0, delayConfidence=missing;
    bool autoAligned=false;
    int monitorRoute = -2;
    bool overloaded = false;
    double binHz = 0, enbwHz = 0;
    double peakHz = missing, peakDb = missing, floorDbHz = missing;
    double relativeDb = missing;
    Levels levels;
    Loudness loudness;
    Tone tone;
    measurement::Intermodulation intermod;
    // Spectrum units are dBFS (peak-sine convention) or dBFS/Hz.
    std::vector<float> spectrum, reference, hold;
    // ACF/real cepstrum indexed by samples, or H1 in dB with MSC per bin.
    std::vector<float> auxiliary, coherence, phaseDeg;
    std::vector<float> impulse,groupDelayMs;
    std::vector<Stereo> waveform;
};

struct Line {
    std::uint64_t end = 0;
    Boundary boundary = Boundary::None;
    std::vector<float> bins; // Single STFT frame, independent of spectrum smoothing
    std::vector<Stereo> pcm; // Only the new PCM since the previous display row
    std::vector<float> reference; // Same instant and window as bins, if paired
    int delay = 0;
    int monitorRoute = -2;
    double appliedDelay=0;
};
using FramePtr = std::shared_ptr<const Frame>;

// Deterministic incremental DSP API. May also be driven offline without a worker.
class AnalysisEngine {
public:
    using Output = std::function<void(FramePtr, Line)>;
    explicit AnalysisEngine(const Settings& settings);
    ~AnalysisEngine();
    void push(const Packet& packet, const Output& output);
    // A bounded run with the same excitation as the live analyzer. Starts
    // a fresh sequence each time, without a wall clock, audio device or UI.
    void referenceFrames(std::uint64_t frames, const Output& output);
    void clearHold();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct Update {
    bool changed = false;
    FramePtr latest;
    std::vector<Line> lines;
    std::uint64_t dropped = 0, gaps = 0, skippedLines = 0;
    Boundary lastBoundary = Boundary::None;
    std::string error;
};

// One worker per open analyzer. The mutex only connects the worker and GUI.
// A slow GUI loses old display rows without stalling the PCM producer.
class AnalysisWorker {
public:
    explicit AnalysisWorker(std::shared_ptr<AudioStream> stream);
    ~AnalysisWorker();
    AnalysisWorker(const AnalysisWorker&) = delete;
    AnalysisWorker& operator=(const AnalysisWorker&) = delete;
    void start(const Settings& settings);
    void stop();
    void clearHold() noexcept { clearHold_.store(true, std::memory_order_relaxed); }
    Update take();
private:
    void publish(FramePtr frame, Line line);
    std::shared_ptr<AudioStream> stream_;
    std::mutex mutex_;
    std::atomic_bool clearHold_{false};
    std::uint64_t baseline_ = 0;
    Update pending_;
    std::jthread worker_;
};

} // namespace sdrx::audio
