#include "dsp/DspUtil.h"
#include "dsp/StreamKernels.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sdrx {
namespace {

double windowValue(WindowType type, std::size_t n, std::size_t size) {
    const double x = static_cast<double>(n) / static_cast<double>(std::max<std::size_t>(1, size - 1));
    switch (type) {
    case WindowType::Rectangular:
        return 1.0;
    case WindowType::Hann:
        return 0.5 - 0.5 * std::cos(kTwoPi * x);
    case WindowType::Hamming:
        return 0.54 - 0.46 * std::cos(kTwoPi * x);
    case WindowType::Blackman:
        return 0.42 - 0.5 * std::cos(kTwoPi * x) + 0.08 * std::cos(2.0 * kTwoPi * x);
    case WindowType::FlatTop:
        return 0.21557895 - 0.41663158 * std::cos(kTwoPi * x) + 0.277263158 * std::cos(2.0 * kTwoPi * x)
               - 0.083578947 * std::cos(3.0 * kTwoPi * x) + 0.006947368 * std::cos(4.0 * kTwoPi * x);
    case WindowType::Nuttall:
        return 0.355768 - 0.487396 * std::cos(kTwoPi * x) + 0.144232 * std::cos(2.0 * kTwoPi * x)
               - 0.012604 * std::cos(3.0 * kTwoPi * x);
    case WindowType::BlackmanHarris:
        return 0.35875 - 0.48829 * std::cos(kTwoPi * x) + 0.14128 * std::cos(2.0 * kTwoPi * x)
               - 0.01168 * std::cos(3.0 * kTwoPi * x);
    }
    return 1.0;
}

} // namespace

std::vector<float> makeWindow(std::size_t size, WindowType type) {
    std::vector<float> window(size, 1.0f);
    if (size <= 1) {
        return window;
    }
    for (std::size_t i = 0; i < size; ++i) {
        window[i] = static_cast<float>(windowValue(type, i, size));
    }
    return window;
}

std::vector<float> designLowpass(std::size_t taps, double cutoffNormalized, WindowType type) {
    if (taps < 3) {
        taps = 3;
    }
    if (taps % 2 == 0) {
        ++taps;
    }
    if (!std::isfinite(cutoffNormalized) || cutoffNormalized <= 0.0 || cutoffNormalized >= 0.5) {
        throw std::invalid_argument("Low-pass cutoff must be between zero and Nyquist");
    }
    const double fc = cutoffNormalized;
    const std::size_t mid = taps / 2;
    std::vector<float> h(taps, 0.0f);
    double sum = 0.0;
    for (std::size_t n = 0; n < taps; ++n) {
        const double x = static_cast<double>(n) - static_cast<double>(mid);
        const double sinc = (std::abs(x) < 1.0e-12) ? (2.0 * fc)
                                                     : std::sin(kTwoPi * fc * x) / (kPi * x);
        const double w = windowValue(type, n, taps);
        h[n] = static_cast<float>(sinc * w);
        sum += h[n];
    }
    if (std::abs(sum) > 1.0e-12) {
        for (float& v : h) {
            v = static_cast<float>(v / sum);
        }
    }
    return h;
}

void applyWindowCf32(const float* window, cf32* data, std::size_t count) {
    detail::streamKernels().windowIq(data, window, data, count);
}

double powerToDb(double power) {
    return 10.0 * std::log10(std::max(power, 1.0e-30));
}

const char* windowName(WindowType type) {
    switch (type) {
    case WindowType::Rectangular:
        return "rectangular";
    case WindowType::Hann:
        return "hann";
    case WindowType::Hamming:
        return "hamming";
    case WindowType::Blackman: return "blackman";
    case WindowType::FlatTop: return "flat-top";
    case WindowType::Nuttall: return "nuttall";
    case WindowType::BlackmanHarris: return "blackman-harris";
    }
    return "blackman-harris";
}

WindowType windowFromString(std::string_view name) {
    if (name == "rectangular" || name == "none") {
        return WindowType::Rectangular;
    }
    if (name == "hann") {
        return WindowType::Hann;
    }
    if (name == "blackman") return WindowType::Blackman;
    if (name == "flat-top") return WindowType::FlatTop;
    if (name == "nuttall") return WindowType::Nuttall;
    if (name == "hamming") {
        return WindowType::Hamming;
    }
    return WindowType::BlackmanHarris;
}

} // namespace sdrx
