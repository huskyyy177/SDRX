#pragma once

#include "core/Types.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace sdrx {

enum class WindowType {
    Rectangular,
    Hann,
    Hamming,
    BlackmanHarris,
    Blackman,
    FlatTop,
    Nuttall,
};

std::vector<float> makeWindow(std::size_t size, WindowType type);
std::vector<float> designLowpass(std::size_t taps, double cutoffNormalized, WindowType type = WindowType::Hamming);
void applyWindowCf32(const float* window, cf32* data, std::size_t count);

double powerToDb(double power);
const char* windowName(WindowType type);
WindowType windowFromString(std::string_view name);

} // namespace sdrx
