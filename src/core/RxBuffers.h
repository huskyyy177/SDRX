// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <string>
#include <vector>

namespace sdrx {

enum class RxBufferMode { Driver, Automatic, Manual };

struct RxBufferSettings {
    RxBufferMode mode = RxBufferMode::Driver;
    int size = 0, count = 0; // Zero omits the corresponding stream argument.
    bool operator==(const RxBufferSettings&) const = default;
};
using RxBufferProfiles = std::map<std::string, RxBufferSettings>;

struct RxBufferField {
    std::string key;
    int driverDefault = 0, minimum = 0, maximum = 0, step = 1;
    std::vector<int> choices;
    bool accepts(int value) const;
    int nearest(double target) const;
};

struct RxBuffers {
    RxBufferField length, count;
    bool bytes = false, rtl = false;
    int unitsPerSample = 0; // Unknown wire format disables time estimates.
    bool available() const { return !length.key.empty() || !count.key.empty(); }
    bool automatic() const { return unitsPerSample > 0 && !length.key.empty(); }
    bool accepts(const RxBufferSettings& settings) const;
    int autoSize(double hardwareRate) const;
    RxBufferSettings request;
    int size = 0, depth = 0, mtu = 0;
    double intervalMs = 0;
    bool fallback = false;
    std::map<std::string, std::string> arguments(double hardwareRate);
};

} // namespace sdrx
