#pragma once

#include <string_view>

namespace sdrx {

struct SourceChoice {
    std::string_view id;
    const char* label;
    int backend;
    const char* driver;
    double defaultCenter;
};

inline constexpr SourceChoice kSourceChoices[] = {
    {"demo", "演示信号", 0, "", 100e6},
    {"file", "IQ 文件回放", 1, "", 100e6},
    {"soapy", "SoapySDR · 通用设备", 2, "", 100e6},
    {"rtl_tcp", "RTL-SDR TCP", 3, "", 100e6},
    {"rtl_usb", "RTL-SDR USB", 2, "rtlsdr", 100e6},
    {"airspy", "Airspy R2 / Mini", 2, "airspy", 100e6},
    {"airspyhf", "Airspy HF+ 系列", 2, "airspyhf", 7.2e6},
    {"hackrf", "HackRF", 2, "hackrf", 100e6},
    {"funcube", "FUNcube Dongle Pro", 8, "", 100e6},
    {"funcube_plus", "FUNcube Dongle Pro+", 9, "", 100e6},
    {"spyserver", "Airspy SpyServer", 4, "", 100e6},
    {"rfspace", "RFSPACE 网络电台", 5, "", 25e6},
    {"aor_iq", "AOR IQ", 7, "", 7.2e6},
    {"audio_iq", "声卡基带输入", 6, "", 100e6},
    {"kiwi", "KiwiSDR 网络接收机", 10, "", 7.2e6},
    {"udp_iq", "UDP I/Q · GNU Radio CF32", 11, "", 100e6},
    {"remoteiq", "Remote I/Q · Cauchy MDS", 12, "", 100e6},
    {"pluto", "PlutoSDR", 2, "plutosdr", 100e6},
    {"lime", "LimeSDR", 2, "lime", 100e6},
    {"blade", "bladeRF", 2, "bladerf", 100e6},
    {"sdrplay", "SDRplay", 2, "sdrplay", 100e6},
};

inline const SourceChoice* findSourceChoice(std::string_view id) {
    if (id == "wav" || id == "raw" || id == "sigmf" || id == "sdriq") id = "file";
    for (const auto& source : kSourceChoices)
        if (source.id == id) return &source;
    return nullptr;
}

} // namespace sdrx
