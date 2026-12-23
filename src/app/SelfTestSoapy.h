#pragma once

#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY

#include <SoapySDR/Constants.h>
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Registry.hpp>
#include <SoapySDR/Version.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <complex>
#include <cmath>
#include <thread>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace sdrx::selftest {

inline std::atomic<int> txOpened{}, txActivated{}, txReleased{}, txClosed{}, txWrites{}, duplexReads{}, simultaneousWrites{};
enum class RxFault { None, Nonfinite, OutOfRange, Throw, Offset, FailRollback };
inline std::atomic<RxFault> loFault{},gainFault{},ppmFault{},stageFault{},agcFault{};
inline std::atomic<bool> actualAgc{};
inline std::atomic<double> actualLo{},actualGain{},actualPpm{};
inline double injectReadback(std::atomic<RxFault>& fault,double actual) {
    switch (fault.exchange(RxFault::None)) {
    case RxFault::Nonfinite: return std::numeric_limits<double>::quiet_NaN();
    case RxFault::OutOfRange: return 2.1e9;
    case RxFault::FailRollback: fault=RxFault::Throw; return -5000;
    case RxFault::Throw: throw std::runtime_error("模拟读回失败");
    case RxFault::Offset: return actual+20000000;
    default: return actual;
    }
}
// This factory is registered only by the self-test and GUI smoke-test cases.
// It does not appear in normal enumeration or touch USB/network hardware.
class ControllerMockSoapyDevice final : public SoapySDR::Device {
public:
    explicit ControllerMockSoapyDevice(const SoapySDR::Kwargs& args)
        : profile_(args.contains("profile") ? args.at("profile") : "full") {
        if (fixed()) { rate_ = 768000; frequency_ = 10000000; }
        if (rtl()) rate_ = 2400000;
        if (airspy()) rate_ = 3000000;
    }

    std::string getDriverKey() const override {
        if (airspy()) return "Airspy";
        return rtl() ? "rtlsdr" : "sdrx_controller_test";
    }
    std::string getHardwareKey() const override {
        if (rtl()) return "R820T";
        if (airspy()) return "Airspy Mini (模拟)";
        if (fixed()) return "HF · fixed rate (模拟)";
        if (staged()) return "多天线 · 分级增益 (模拟)";
        return "controller test receiver";
    }
    bool getFullDuplex(int,size_t) const override { return profile_=="tx_duplex"; }
    size_t getNumChannels(int direction) const override { return direction == SOAPY_SDR_RX || profile_.starts_with("tx_") ? 1 : 0; }

    std::vector<double> listSampleRates(int, size_t) const override {
        if (profile_ == "calibration" || profile_ == "tx_duplex") return {240000};
        if (fixed()) return {768000};
        if (rtl()) return {1024000, 2400000};
        if (airspy()) return {3000000, 6000000};
        if (staged()) return {1000000, 2400000, 6000000};
        return {6000000, 30720000};
    }
    SoapySDR::RangeList getSampleRateRange(int direction, size_t channel) const override {
        if (staged()) return {{1000000, 6000000, 100000}};
        SoapySDR::RangeList ranges;
        for (const auto rate : listSampleRates(direction, channel)) ranges.emplace_back(rate, rate);
        return ranges;
    }
    void setSampleRate(int direction, size_t, double value) override {
        if (direction==SOAPY_SDR_TX) { txRate_ = value; return; }
        if (staged() && value == 4000000) throw std::runtime_error("模拟驱动拒绝此速率");
        rate_ = profile_.starts_with("tx_") || profile_ == "calibration" || fixed() || rtl() || airspy() ? value : value - 16;
    }
    double getSampleRate(int direction, size_t) const override { return direction==SOAPY_SDR_TX ? txRate_ : rate_; }

    SoapySDR::RangeList getFrequencyRange(int, size_t) const override {
        if (fixed()) return {{80000, 31000000}};
        if (airspy()) return {{24000000, 1800000000}};
        if (rtl()) return direct_ ? SoapySDR::RangeList{{100000, 28800000}} : SoapySDR::RangeList{{24000000, 1766000000}};
        return {{1000000, 2000000000}};
    }
    void setFrequency(int direction, size_t channel, double value, const SoapySDR::Kwargs&) override {
        const auto range = getFrequencyRange(direction, channel).front();
        if (value < range.minimum() || value > range.maximum()) throw std::runtime_error("模拟驱动频率越界");
        (direction==SOAPY_SDR_TX ? txFrequency_ : frequency_) = std::round(value / 100.0) * 100.0;
    }
    double getFrequency(int direction, size_t) const override {
        if (direction==SOAPY_SDR_TX) return txFrequency_;
        actualLo=frequency_; return injectReadback(loFault,frequency_);
    }

    std::vector<std::string> listAntennas(int, size_t) const override {
        return staged() ? std::vector<std::string>{"RX A", "RX B", "拒绝测试端口"} : std::vector<std::string>{"RX"};
    }
    std::string getAntenna(int, size_t) const override { return staged() ? antenna_ : "RX"; }
    void setAntenna(int, size_t, const std::string& name) override {
        if (name == "拒绝测试端口") throw std::runtime_error("模拟驱动拒绝此端口");
        antenna_ = name;
    }
    SoapySDR::RangeList getBandwidthRange(int, size_t) const override {
        return staged() ? SoapySDR::RangeList{{0, 0}, {200000, 500000, 100000}, {1200000, 1200000}}
                        : SoapySDR::RangeList{};
    }
    double getBandwidth(int, size_t) const override { return bandwidth_; }
    void setBandwidth(int, size_t, double hz) override {
        if (hz == 1200000) throw std::runtime_error("模拟驱动拒绝此带宽");
        bandwidth_ = hz == 500000 ? 480000 : hz;
    }

    std::vector<std::string> listGains(int, size_t) const override {
        if (fixed()) return {};
        if (staged()) return {"LNA", "VGA"};
        if (airspy()) return {"LNA", "MIX", "VGA"};
        return {"LNA"};
    }
    SoapySDR::Range getGainRange(int, size_t) const override {
        if (fixed()) return {0, 0};
        if (staged()) return {0, 40, 1};
        if (airspy()) return {0, 45, 1};
        return {-6, 48, 0.5};
    }
    SoapySDR::Range getGainRange(int, size_t, const std::string& name) const override {
        if (airspy()) return {0, 15, 1};
        if (!staged()) return {0, 0};
        return name == "LNA" ? SoapySDR::Range{0, 24, 8} : SoapySDR::Range{0, 16, 2};
    }
    void setGain(int, size_t, double value) override {
        if (staged()) {
            lna_ = std::min(24.0, std::floor(value / 8) * 8);
            vga_ = std::round((value - lna_) / 2) * 2;
        }
        gain_ = std::round(value * 2) / 2;
    }
    double getGain(int, size_t) const override {
        if (airspy()) return lna_ + mix_ + vga_;
        actualGain=staged() ? lna_+vga_ : gain_;
        return injectReadback(gainFault,actualGain);
    }
    void setGain(int, size_t, const std::string& name, double value) override {
        if (airspy()) {
            if (name == "LNA") lna_ = value;
            else if (name == "MIX") mix_ = value;
            else if (name == "VGA") vga_ = value;
            return;
        }
        if (name == "LNA") lna_ = std::round(value / 8) * 8;
        else vga_ = std::round(value / 2) * 2;
    }
    double getGain(int, size_t, const std::string& name) const override {
        if (name == "MIX") return mix_;
        return injectReadback(stageFault,name == "LNA" ? lna_ : vga_);
    }

    SoapySDR::ArgInfoList getSettingInfo() const override {
        SoapySDR::ArgInfoList options;
        if (rtl()) {
            SoapySDR::ArgInfo direct;
            direct.key = "direct_samp";
            direct.options = {"0", "2"};
            options.push_back(direct);
            SoapySDR::ArgInfo offset;
            offset.key = "offset_tune";
            offset.type = SoapySDR::ArgInfo::BOOL;
            options.push_back(offset);
        }
        if (airspy()) {
            SoapySDR::ArgInfo packing;
            packing.key = "bitpack";
            packing.type = SoapySDR::ArgInfo::BOOL;
            options.push_back(packing);
        }
        if (rtl() || staged() || airspy()) {
            SoapySDR::ArgInfo bias;
            bias.key = "biastee";
            bias.type = SoapySDR::ArgInfo::BOOL;
            options.push_back(bias);
        }
        return options;
    }
    void writeSetting(const std::string& key, const std::string& value) override {
        if (key == "offset_tune") throw std::runtime_error("R820T offset tune is unsupported");
        if (key == "biastee") bias_ = value == "true";
        if (key == "bitpack") packing_ = value == "true";
        if (key == "direct_samp") direct_ = value == "2";
    }
    std::string readSetting(const std::string& key) const override {
        if (key == "direct_samp") return direct_ ? "2" : "0";
        if (key == "biastee") return bias_ ? "true" : "false";
        if (key == "bitpack") return packing_ ? "true" : "false";
        return "false";
    }

    bool hasGainMode(int, size_t) const override { return !fixed() && profile_ != "basic"; }
    void setGainMode(int direction, size_t channel, bool enabled) override {
        if (!hasGainMode(direction, channel) && enabled) throw std::runtime_error("Controller test device has no hardware AGC");
        automaticGain_ = enabled;
    }
    bool getGainMode(int, size_t) const override {
        actualAgc=automaticGain_;
        return injectReadback(agcFault,automaticGain_ ? 1. : 0.)==1.;
    }

    bool hasFrequencyCorrection(int, size_t) const override { return !fixed() && profile_ != "basic"; }
    void setFrequencyCorrection(int direction, size_t channel, double value) override {
        if (!hasFrequencyCorrection(direction, channel) && value != 0.0) throw std::runtime_error("Controller test device has no PPM control");
        ppm_ = std::round(value);
    }
    double getFrequencyCorrection(int, size_t) const override { actualPpm=ppm_; return injectReadback(ppmFault,ppm_); }

    SoapySDR::Stream* setupStream(int direction, const std::string& format, const std::vector<size_t>&,
                                const SoapySDR::Kwargs&) override {
        if (direction==SOAPY_SDR_TX) {
            if (!profile_.starts_with("tx_") || format!="CF32") throw std::runtime_error("unexpected test TX format");
            ++txOpened;
            if (profile_=="tx_slow") std::this_thread::sleep_for(std::chrono::milliseconds(90));
        }
        return direction==SOAPY_SDR_TX ? txHandle() : reinterpret_cast<SoapySDR::Stream*>(this);
    }
    size_t getStreamMTU(SoapySDR::Stream*) const override { return 1024; }
    void closeStream(SoapySDR::Stream* stream) override { if (stream==txHandle()) ++txClosed; }
    int activateStream(SoapySDR::Stream* stream, int, long long, size_t) override {
        if (stream==txHandle()) ++txActivated; else rxActive_=true;
        return 0;
    }
    int deactivateStream(SoapySDR::Stream* stream, int, long long) override {
        if (stream==txHandle()) ++txReleased; else rxActive_=false;
        return 0;
    }
    int writeStream(SoapySDR::Stream* stream, const void* const*, size_t count, int&, long long, long timeoutUs) override {
        if (stream!=txHandle() || !profile_.starts_with("tx_") || timeoutUs>50000 || timeoutUs<1) return SOAPY_SDR_STREAM_ERROR;
        if (profile_=="tx_duplex" && rxActive_) ++simultaneousWrites;
        ++txWrites;
        if (profile_=="tx_disconnect") return SOAPY_SDR_STREAM_ERROR;
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        return int(std::min<size_t>(64,count)); // Force short writes and back pressure.
    }
    int readStream(SoapySDR::Stream*, void* const* buffers, size_t count, int& flags, long long&, long) override {
        if (profile_ == "calibration" || profile_ == "tx_duplex") {
            if (profile_ == "tx_duplex") ++duplexReads;
            // Fixed amplitude 1/8, +24 kHz at 240 kSa/s. Advance continuously across short reads.
            auto* iq = static_cast<std::complex<float>*>(buffers[0]);
            for (std::size_t i = 0; i < count; ++i) {
                iq[i] = std::polar(0.125f, static_cast<float>(toneIndex_ * 0.6283185307179586));
                toneIndex_ = (toneIndex_ + 1) % 10;
            }
            flags = 0;
            std::this_thread::sleep_for(std::chrono::duration<double>(count/240000.0));
            return int(count);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return SOAPY_SDR_TIMEOUT;
    }

private:
    SoapySDR::Stream* txHandle() { return reinterpret_cast<SoapySDR::Stream*>(&txStreamTag_); }
    char txStreamTag_{};
    std::atomic_bool rxActive_{};
    double txRate_=48000, txFrequency_=100000000;
    unsigned toneIndex_ = 0;
    bool fixed() const { return profile_ == "fixed"; }
    bool rtl() const { return profile_ == "rtl"; }
    bool airspy() const { return profile_ == "airspy"; }
    bool staged() const { return profile_ == "staged"; }
    std::string profile_;
    std::string antenna_ = "RX A";
    bool bias_ = false;
    bool direct_ = false;
    bool packing_ = false;
    double lna_ = 0, mix_ = 0, vga_ = 0, bandwidth_ = 200000;
    bool automaticGain_ = false;
    double rate_ = 6000000, frequency_ = 100000000, gain_ = 20, ppm_ = 0;
};

inline SoapySDR::KwargsList findControllerMockDevice(const SoapySDR::Kwargs& args) {
    const auto driver = args.find("driver");
    if (driver == args.end() || driver->second != "sdrx_controller_test") return {};
    auto found = args;
    found["label"] = "SDRX controller test receiver";
    return {found};
}

inline SoapySDR::Device* makeControllerMockDevice(const SoapySDR::Kwargs& args) {
    return new ControllerMockSoapyDevice(args);
}

inline const SoapySDR::Registry& registration() {
    static const SoapySDR::Registry instance("sdrx_controller_test", &findControllerMockDevice,
                                            &makeControllerMockDevice, SOAPY_SDR_ABI_VERSION);
    return instance;
}

inline bool mockAirspyConnected = false;

inline SoapySDR::KwargsList findMockAirspy(const SoapySDR::Kwargs& args) {
    const auto driver = args.find("driver");
    if (!mockAirspyConnected || driver == args.end() || driver->second != "airspy") return {};
    return {{{"driver", "airspy"}, {"profile", "airspy"}, {"label", "Airspy Mini (模拟)"}}};
}

inline const SoapySDR::Registry& airspyRegistration() {
    static const SoapySDR::Registry instance("airspy", &findMockAirspy,
                                            &makeControllerMockDevice, SOAPY_SDR_ABI_VERSION);
    return instance;
}

} // namespace sdrx::selftest

#endif
