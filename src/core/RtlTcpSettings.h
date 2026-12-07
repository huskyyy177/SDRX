#pragma once

#include <cstdint>
#include <string>

namespace sdrx {

struct RtlTcpSettings {
    std::string host = "localhost";
    int port = 1234;
    int sampleRate = 2400000;
    int gainTenthsDb = 200;
    int ppm = 0;
    bool tunerAgc = false;
};

inline bool validRtlTcpRate(int hz) {
    return (hz > 225000 && hz <= 300000) || (hz > 900000 && hz <= 3200000);
}

inline constexpr std::uint32_t kRtlTcpMaxFrequency = UINT32_MAX;

} // namespace sdrx
