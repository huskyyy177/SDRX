#pragma once

#include "core/AirspySettings.h"
#include "core/RxBuffers.h"
#include "core/SampleSource.h"
#include "core/SoapyFrontendSettings.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sdrx {
class CoherentCapture;

struct SoapyDeviceInfo {
    std::string id;
    std::string label;
    std::string driver;
    // The complete Soapy device argument string, suitable for deviceArgs below.
    std::string args;
};

struct SoapySourceSettings {
    std::string deviceArgs;
    double sampleRate = 240000.0;
    double centerFrequency = 100.0e6;
    double gain = 20.0;
    double frequencyCorrection = 0.0;
    bool automaticGain = false;
    int directSampling = 0;
    bool rtlAgc = false;
    bool offsetTuning = false;
    bool biasTee = false;
    bool bitpack = false;
    unsigned decimation = 1;
    // Displayed RF = device LO + external converter shift.
    double frequencyShift = 0.0;
    SoapyFrontendSettings frontend;
    AirspySettings airspy;
    RxBufferSettings buffers;
};

struct SoapyRetune {
    double minimum=1, maximum=kMaxReceiveFrequencyHz;
    std::function<std::optional<double>(double)> gainForCenter;
};

struct SoapyValueRange {
    double minimum = 0.0;
    double maximum = 0.0;
    double step = 0.0;
};

struct SoapyGainStage {
    std::string name;
    SoapyValueRange range;
    std::vector<double> steps;
    void readTenths(std::string_view table);
};

// Empty rate metadata means the driver setter remains the authority. A range
// with step == 0 is continuous; a nonzero step is relative to its minimum.
struct SoapyCapabilities {
    bool known = false;
    std::size_t channelCount = 0, channel = 0;
    std::vector<std::string> clockSources, timeSources;
    std::string currentClock, currentTime;
    bool ppsEpoch=false;
    bool trackingSupported = false, hdrSupported = false;
    std::string driverKey;
    std::string hardwareKey;
    std::string calibrationId;
    std::string bufferProfile;
    RxBuffers buffers;
    std::vector<std::string> antennas;
    std::vector<SoapyGainStage> gainStages;
    std::vector<double> bandwidths;
    std::vector<SoapyValueRange> bandwidthRanges;
    std::vector<SoapyValueRange> frequencyRanges;
    std::vector<int> directSamplingModes;
    double initialSampleRate = 0.0;
    double initialFrequency = 0.0;
    bool fullDuplexTx = false;
    bool gainSupported = false;
    bool agcSupported = false;
    bool ppmSupported = false;
    bool directSamplingSupported = false;
    bool rtlAgcSupported = false;
    bool offsetTuningSupported = false;
    bool biasTeeSupported = false;
    bool bitpackSupported = false;
    bool airspyGainPresets = false;
    double gainMinimum = 0.0;
    double gainMaximum = 0.0;
    double gainStep = 0.0;
    std::vector<double> sampleRates;
    std::vector<SoapyValueRange> sampleRateRanges;

    bool supportsSampleRate(double rate) const;
    bool supportsBandwidth(double hz) const;
    bool supportsFrequency(double hz) const;
};

// Selected hardware RX channel, delivered as normalized complex float samples. The source
// never substitutes generated samples when a device or driver is unavailable.
class SoapySource final : public ISampleSource {
public:
    explicit SoapySource(SoapySourceSettings settings = {}, const RxBufferProfiles* profiles = nullptr);
    ~SoapySource() override;

    SoapySource(const SoapySource&) = delete;
    SoapySource& operator=(const SoapySource&) = delete;

    // The optional selector also supports SoapyRemote, e.g.
    // driver=remote,remote=192.168.1.20,remote:driver=rtlsdr.
    static std::vector<SoapyDeviceInfo> enumerate(std::string* error = nullptr,
                                                   const std::string& filterArgs = {});
    static SoapyCapabilities queryCapabilities(const std::string& deviceArgs,
                                               std::string* error = nullptr, unsigned channel = 0);
    static bool available();

    const SourceInfo& info() const override;
    std::ptrdiff_t read(cf32* dst, std::size_t maxSamples) override;
    std::optional<std::int64_t> lastReadTimeNs() const override { return blockTimeNs_; }
    std::optional<SampleGap> lastReadGap() const override { return blockGap_; }
    std::uint64_t overflowEvents() const override;
    bool start(std::string* error = nullptr) override;
    void requestStop() override;
    void stop() override;
    std::string lastError() const override;
    bool setCenterFrequency(double hz) override;
    bool retune(double hz,const SoapyRetune& request);
    std::uint64_t failedChanges() const;
    bool setGain(double db) override;
    bool setFrequencyCorrection(double ppm) override;
    bool setAutomaticGain(bool enabled) override;
    bool setAntenna(const std::string& antenna);
    bool setHardwareBandwidth(double hz);
    bool setGainStage(const std::string& name, double db);
    bool setDeviceOption(const std::string& key, const std::string& value);
    bool setFrequencyShift(double hz);
    void setDualCapture(std::shared_ptr<CoherentCapture> capture);
    bool setNextPps(std::int64_t ns);

    bool isOpen() const;
    const std::string& error() const;
    const SoapyCapabilities& capabilities() const;
    const SoapySourceSettings& settings() const;
    double frequencyCorrectionPpm() const override { return settings().frequencyCorrection; }

private:
    std::optional<std::int64_t> blockTimeNs_;
    SampleGap blockGap_;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sdrx
