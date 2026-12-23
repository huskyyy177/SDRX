#pragma once
#include "core/Types.h"
#include <complex>
#include <cstddef>
#include <limits>

namespace sdrx::detail {
using Oscillator = std::complex<double>;
enum class Detector { Real, Envelope, Power, Iq };
enum class GateLayout { Mono, Stereo, Fold };
struct AudioState { double low{}, previousInput{}, dc{}; };
struct SpectrumPeak {
    float db = -std::numeric_limits<float>::infinity();
    std::size_t bin = 0;
    void include(float value, std::size_t index) {
        if (value > db) { db = value; bin = index; }
    }
};
struct StreamKernels {
    void (*mix)(const cf32*, cf32*, std::size_t, Oscillator&, Oscillator);
    void (*detect)(const cf32*, float*, float*, std::size_t, Detector, float);
    void (*fm)(const cf32*, float*, std::size_t, cf32&, float);
    void (*filter)(float*, std::size_t, AudioState&, double alpha, bool trackLow, bool useLow, double dcPole);
    void (*gate)(const float*, float*, std::size_t frames, GateLayout, double&, double target, double pole);
    void (*pack)(const float*, const float*, float*, std::size_t);
    void (*split)(const float*, float*, float*, std::size_t);
    void (*mixAudio)(const float*, float*, std::size_t frames, float left, float right);
    void (*scale)(float*, std::size_t, float);
    void (*matrix)(float* sum, float* difference, std::size_t);
    void (*monitor)(float*, std::size_t, double origin, double step, std::size_t offset);
    double (*energy)(const cf32*, std::size_t);
    void (*wiener)(const float* power, const float* estimate, float* noise, float* prior, float* gains,
                   std::size_t bins, double strength, double floor, bool initialize);
    void (*windowIq)(const cf32*, const float* window, cf32* bins, std::size_t);
    void (*windowReal)(const float*, const float* window, cf32* bins, std::size_t);
    void (*overlapIq)(const cf32* bins, const float* window, cf32* output, std::size_t, float scale);
    void (*overlapReal)(const cf32* bins, const float* window, float* output, std::size_t, float scale);
    void (*addPower)(const cf32*, float* power, std::size_t, float scale);
    void (*audioPower)(const float*, float* power, std::size_t frames, unsigned channels);
    void (*estimateNoise)(const float* power, float* estimate, std::size_t bins, float factor);
    void (*conjugateGain)(cf32* bins, const float* gain, std::size_t);
    void (*spectralGate)(cf32* bins, float* gain, std::size_t, float threshold);
    void (*fmReplica)(cf32* band, std::size_t, double& amplitude, double alpha, float strength);
    void (*subtractRotated)(const cf32* delayed, const cf32* replica, cf32* output, std::size_t, cf32 phase);
    void (*echoOutput)(const cf32*, const cf32*, std::size_t, cf32&, float&);
    void (*echoUpdate)(const cf32*, cf32*, std::size_t, cf32);
    SpectrumPeak (*spectrumDb)(const cf32*, float* history, float* db, float* raw, std::size_t,
                                double scale, float attack, float decay, bool smooth);
    void (*mergePeaks)(float* held, const float* incoming, std::size_t bins);
};
float localNoiseMedian(const float* power, std::size_t bins, std::size_t bin);
const StreamKernels& streamKernels();
const StreamKernels& scalarStreams();
const StreamKernels& avx2Streams(); // call only after CPU detection
} // namespace sdrx::detail
