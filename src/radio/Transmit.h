#pragma once
#include "core/Types.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace sdrx::radio {
enum class TxMode { Am, Nfm, Wfm, Usb, Lsb, Dsb, Cw, Carrier, Rtty, Packet, IqFile, Dot15, Dv1600, Dv700, M17, Lora, Ais, Atv625, Atv525, Drm, DvbS, DvbT, DvbT2, DabEnsemble, DvbS2, Angel61, UdpInput, RemoteInput, Sweep };
struct TxModule { TxMode mode; const char* id; const char* label; };
inline constexpr TxModule txModules[] = {
    {TxMode::Am,"am","AM"},{TxMode::Nfm,"nfm","NFM"},{TxMode::Wfm,"wfm","WFM"},
    {TxMode::Usb,"usb","USB"},{TxMode::Lsb,"lsb","LSB"},{TxMode::Dsb,"dsb","DSB"},
    {TxMode::Sweep,"sweep","步进扫频载波"},
    {TxMode::Cw,"cw","CW · Morse"},{TxMode::Carrier,"carrier","连续载波"},{TxMode::Rtty,"rtty","RTTY · ITA2"},
    {TxMode::Packet,"ax25","AX.25 · AFSK1200"},{TxMode::IqFile,"iqfile","File Source · .sdriq"},
    {TxMode::UdpInput,"udpin","UDP Source · GNU Radio CF32"}, {TxMode::RemoteInput,"remotein","Remote Source · FEC I/Q"},
    {TxMode::Angel61,"angel61","Angel61 · WB Opus 18.4k"},
    {TxMode::M17,"m17","M17 · Codec2 3200"},{TxMode::Ais,"ais","AIS · 单时隙二进制广播"},{TxMode::Lora,"lora","LoRa · SF7 / 125 kHz / 4:5"},
    {TxMode::Dv1600,"dv1600","FreeDV 1600"},{TxMode::Dv700,"dv700","FreeDV 700D"},
    {TxMode::Atv625,"atv625","ATV · 625/50 亮度"},{TxMode::Atv525,"atv525","ATV · 525/59.94 亮度"},
    {TxMode::DvbT,"dvbt","DVB-T · 地面电视"},{TxMode::DvbT2,"dvbt2","DVB-T2 · 地面电视"},
    {TxMode::DabEnsemble,"dab","DAB / DAB+ · Mode I 节目复用流"},
    {TxMode::DvbS2,"dvbs2","DATV · DVB-S2 QPSK 1/2"},
    {TxMode::DvbS,"dvbs","DATV · DVB-S QPSK 1/2"},
    {TxMode::Drm,"drm","DRM30 · B / 10 kHz / HE-AAC"},
    {TxMode::Dot15,"dot15","IEEE 802.15.4 · 2.4 GHz O-QPSK"}
};
struct TxChannel {
    TxMode mode = TxMode::Nfm;
    double offset = 0, tone = 1000, deviation = 2500, baud = 45.45, shift = 170;
    std::string text = "SDRX TEST", source = "NOCALL", destination = "APRS";
    int dac=0, function=0, symbolRate=250000, tvWidthKhz=8000;
    std::string bindAddress="127.0.0.1";
    int listenPort=7355;
    std::filesystem::path input;
    std::vector<std::uint8_t> picture;
    bool microphone = false;
    std::shared_ptr<std::atomic_bool> straightKey;
    std::shared_ptr<std::atomic_uint> paddle;
    unsigned paddleWpm=20;
    double sweepEnd = 10000, sweepStep = 1000;
    int dwellMs = 100;
    std::string microphoneKey; // Pinned only for a locally authorized remote trigger.
};
std::string defaultTxMicrophoneKey();
// One generator per mounted channel. A callback boundary never restarts an oscillator or symbol.
class TxMixer {
public:
    using Clock = std::chrono::steady_clock;
    TxMixer(std::span<const TxChannel> channels, int rate, const std::atomic<bool>* cancel=nullptr,
            Clock::time_point deadline=Clock::time_point::max());
    ~TxMixer();
    void read(std::span<cf32> out);
private:
    struct Voice;
    std::vector<std::unique_ptr<Voice>> voices_;
};
enum class Output { File, Udp, Hardware, Remote };
struct OutputSpec {
    Output type = Output::File;
    std::filesystem::path file;
    std::string endpoint;
    int port = 7355, rate = 240000, seconds = 5;
    double frequency = 100e6, gain = 0;
    std::vector<double> centers; // Optional one-pass local hardware test frequencies.
    int centerDwellMs=200;
};
void transmit(std::span<const TxChannel> channels, const OutputSpec& spec, const std::atomic<bool>& cancel,
              const std::function<void()>& onKeyed = {});
} // namespace sdrx::radio
