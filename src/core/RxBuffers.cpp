// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/RxBuffers.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sdrx {

bool RxBufferField::accepts(int value) const {
    if (!value) return true;
    if (key.empty() || value < minimum || value > maximum || (value - minimum) % step) return false;
    return choices.empty() || std::find(choices.begin(), choices.end(), value) != choices.end();
}

int RxBufferField::nearest(double target) const {
    if (key.empty() || !std::isfinite(target)) return 0;
    if (!choices.empty()) {
        return *std::min_element(choices.begin(), choices.end(), [target](int a, int b) {
            return std::abs(target - a) < std::abs(target - b);
        });
    }
    const double steps = (std::clamp(target, double(minimum), double(maximum)) - minimum) / step;
    return minimum + std::min(int(std::round(steps)), (maximum - minimum) / step) * step;
}

bool RxBuffers::accepts(const RxBufferSettings& settings) const {
    switch (settings.mode) {
    case RxBufferMode::Driver: return true;
    case RxBufferMode::Automatic: return automatic();
    case RxBufferMode::Manual: return available() && length.accepts(settings.size) && count.accepts(settings.count);
    }
    return false;
}

int RxBuffers::autoSize(double hardwareRate) const {
    return automatic() ? length.nearest(hardwareRate * .008 * unitsPerSample) : 0;
}

std::map<std::string, std::string> RxBuffers::arguments(double hardwareRate) {
    if (!accepts(request)) throw std::invalid_argument("接收缓冲参数超出驱动支持范围");
    const int requestedSize = request.mode == RxBufferMode::Automatic ? autoSize(hardwareRate) :
                              request.mode == RxBufferMode::Manual ? request.size : 0;
    const int requestedCount = request.mode == RxBufferMode::Manual ? request.count : 0;
    std::map<std::string, std::string> args;
    if (requestedSize) args[length.key] = std::to_string(requestedSize);
    if (requestedCount) args[count.key] = std::to_string(requestedCount);
    size = requestedSize ? requestedSize : length.driverDefault;
    depth = requestedCount ? requestedCount : count.driverDefault;
    intervalMs = automatic() && hardwareRate > 0 ? 1000. * size / unitsPerSample / hardwareRate : 0.;
    return args;
}

} // namespace sdrx
