#include "core/SoapySource.h"
#include "core/ReceiverEngine.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <future>
#include <limits>
#include <map>
#include <stdexcept>

#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
#include <SoapySDR/Constants.h>
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Registry.hpp>
#include <SoapySDR/Version.h>

namespace {

// The mock is invisible to ordinary enumeration. It uses the real Soapy factory
// and virtual device API, but never touches a USB device or a network endpoint.
int liveMockDevices = 0;
int mockStreamSetups = 0;
std::vector<size_t> mockChannels;
long long mockPps = -1;
SoapySDR::Kwargs lastEnumerationArguments;
SoapySDR::Kwargs mockStreamArgs;

class MockSoapyDevice final : public SoapySDR::Device {
public:
    explicit MockSoapyDevice(const SoapySDR::Kwargs& args)
        : controls_(args.find("profile") == args.end() || args.at("profile") != "basic"),
          gainControl_(args.find("profile") == args.end() || args.at("profile") != "no_gain"),
          dual_(args.contains("profile") && args.at("profile")=="dual"),
          rtl_(args.contains("profile") && args.at("profile").starts_with("rtl")),
          overflow_(args.contains("profile") && args.at("profile")=="overflow"),
          jump_(args.contains("profile") && args.at("profile")=="jump"),
          profile_(args.contains("profile") ? args.at("profile") : "") {
        ++liveMockDevices;
    }
    ~MockSoapyDevice() override { --liveMockDevices; }

    std::string getDriverKey() const override {
        if (profile_=="pluto") return "PlutoSDR";
        if (profile_=="blade") return "bladeRF";
        return rtl_ ? "RTLSDR" : "sdrx_test";
    }
    std::string getHardwareKey() const override { return rtl_ ? "FC0013" : "test receiver"; }
    size_t getNumChannels(int direction) const override { return direction == SOAPY_SDR_RX ? (dual_ ? 2 : 1) : 0; }
    std::vector<std::string> listClockSources() const override { return dual_ ? std::vector<std::string>{"internal","external"} : std::vector<std::string>{}; }
    std::vector<std::string> listTimeSources() const override { return dual_ ? std::vector<std::string>{"internal","gpsdo"} : std::vector<std::string>{}; }
    std::string getClockSource() const override { return clock_; }
    std::string getTimeSource() const override { return time_; }
    void setClockSource(const std::string& value) override { clock_=value; }
    void setTimeSource(const std::string& value) override { time_=value; }
    bool hasHardwareTime(const std::string& what) const override { return dual_ && what=="PPS"; }
    void setHardwareTime(long long ns,const std::string& what) override { if (!hasHardwareTime(what)) throw std::runtime_error("Unsupported time domain"); mockPps=ns; }
    std::vector<double> listSampleRates(int, size_t) const override { return {6000000, 10000000, 30720000}; }
    SoapySDR::RangeList getSampleRateRange(int, size_t) const override {
        if (rtl_) return {{225000, 3200000}};
        return {{6000000, 6000000}, {10000000, 10000000}, {30720000, 30720000}};
    }
    void setSampleRate(int, size_t, double value) override { rate_ = value - 16; }
    double getSampleRate(int, size_t) const override { return rate_; }
    SoapySDR::RangeList getFrequencyRange(int, size_t) const override { return {{1000000, 2000000000}}; }
    void setFrequency(int, size_t, double value, const SoapySDR::Kwargs&) override {
        frequency_ = std::round(value / 100) * 100;
    }
    double getFrequency(int, size_t) const override { return frequency_; }
    std::vector<std::string> listGains(int, size_t) const override {
        return gainControl_ ? std::vector<std::string>{"LNA"} : std::vector<std::string>{};
    }
    SoapySDR::Range getGainRange(int, size_t) const override {
        return gainControl_ ? SoapySDR::Range{-6, 48, 0.5} : SoapySDR::Range{0, 0};
    }
    void setGain(int, size_t, double value) override {
        if (!gainControl_) throw std::runtime_error("No gain control");
        gain_ = std::round(value * 2) / 2;
    }
    double getGain(int, size_t) const override { return gain_; }
    bool hasGainMode(int, size_t) const override { return controls_; }
    void setGainMode(int, size_t, bool enabled) override { automaticGain_ = enabled; }
    bool getGainMode(int, size_t) const override { return automaticGain_; }
    bool hasFrequencyCorrection(int, size_t) const override { return controls_; }
    void setFrequencyCorrection(int, size_t, double value) override { ppm_ = std::round(value); }
    double getFrequencyCorrection(int, size_t) const override { return ppm_; }
    SoapySDR::ArgInfoList getSettingInfo() const override {
        if (!controls_) return {};
        SoapySDR::ArgInfoList result;
        for (const auto* key : {"direct_samp", "digital_agc", "offset_tune", "biastee"}) {
            SoapySDR::ArgInfo option;
            option.key = key;
            option.type = option.key == "direct_samp" ? SoapySDR::ArgInfo::STRING : SoapySDR::ArgInfo::BOOL;
            if (option.key == "direct_samp") option.options = {"0", "1", "2"};
            result.push_back(option);
        }
        return result;
    }
    void writeSetting(const std::string& key, const std::string& value) override {
        if (!controls_ || !options_.contains(key)) throw std::runtime_error("Unsupported mock setting");
        options_[key] = value;
    }
    std::string readSetting(const std::string& key) const override {
        return options_.at(key);
    }
    SoapySDR::ArgInfoList getStreamArgsInfo(int, size_t) const override {
        SoapySDR::ArgInfo length, count;
        length.type = count.type = SoapySDR::ArgInfo::INT;
        length.key = profile_ == "blade" ? "buflen" : "bufflen";
        length.units = "bytes";
        length.value = "262144";
        count.key = "buffers"; count.value = "15";
        if (rtl_ || profile_ == "blade") return {length, count};
        if (profile_ == "count_only") return {count};
        if (profile_ == "samples") {
            length.key = "bufferLength"; length.units = "samples";
            length.range = {2048, 65536, 1024};
            length.options = {"4096", "32768", "65536", "5000"};
            return {length};
        }
        if (profile_ == "raw_bytes") return {length};
        if (profile_ == "unavailable") throw std::runtime_error("Optional query unavailable");
        return {};
    }
    SoapySDR::Stream* setupStream(int, const std::string&, const std::vector<size_t>& channels,
                                  const SoapySDR::Kwargs& args) override {
        mockStreamArgs = args;
        if (rtl_) mtu_ = args.contains("bufflen") ? std::stoul(args.at("bufflen")) / 2 : 131072;
        ++mockStreamSetups; mockChannels=channels;
        return reinterpret_cast<SoapySDR::Stream*>(this);
    }
    size_t getStreamMTU(SoapySDR::Stream*) const override { return mtu_; }
    int activateStream(SoapySDR::Stream*, int, long long, size_t) override { return 0; }
    int deactivateStream(SoapySDR::Stream*, int, long long) override { return 0; }
    int readStream(SoapySDR::Stream*, void* const* buffers, size_t count, int& flags, long long& timeNs, long) override {
        if (overflow_) {
            // 101 loud samples, one unknown-length gap, then 202 quiet samples.
            if (readCount_ == 1) { ++readCount_; return SOAPY_SDR_OVERFLOW; }
            if (readCount_ >= 4) return SOAPY_SDR_TIMEOUT;
        }
        count = std::min<std::size_t>(count, 101);
        flags = readCount_ < 2 ? SOAPY_SDR_HAS_TIME : 0;
        timeNs = 123456789000LL + std::llround(readCount_ * (jump_ ? 128.e9 : 101.e9) / rate_); ++readCount_;
        const auto value = jump_ ? sdrx::cf32(readCount_==1 ? 1.f : 0.f) :
            overflow_ ? sdrx::cf32(readCount_ == 1 ? 1.f : .125f) : sdrx::cf32(.25f,-.25f);
        std::fill_n(static_cast<sdrx::cf32*>(buffers[0]), count, value);
        if (dual_ && mockChannels.size()==2) std::fill_n(static_cast<sdrx::cf32*>(buffers[1]),count,sdrx::cf32(1,0));
        return int(count);
    }
    void closeStream(SoapySDR::Stream*) override {}

private:
    unsigned readCount_ = 0;
    size_t mtu_ = 1024;
    bool controls_;
    bool gainControl_;
    bool dual_, rtl_, overflow_, jump_; std::string clock_="internal",time_="internal";
    std::string profile_;
    bool automaticGain_ = false;
    double rate_ = 6000000, frequency_ = 100000000, gain_ = 20, ppm_ = 0;
    std::map<std::string, std::string> options_{{"direct_samp", "0"}, {"digital_agc", "false"},
                                              {"offset_tune", "false"}, {"biastee", "false"}};
};

SoapySDR::KwargsList findMockDevice(const SoapySDR::Kwargs& args) {
    const auto driver = args.find("driver");
    if (driver == args.end() || driver->second != "sdrx_test") return {};
    lastEnumerationArguments = args;
    auto found = args;
    found["label"] = "SDRX test receiver";
    return {found};
}

SoapySDR::Device* makeMockDevice(const SoapySDR::Kwargs& args) { return new MockSoapyDevice(args); }

void registerMockDevice() {
    static const SoapySDR::Registry registration("sdrx_test", &findMockDevice, &makeMockDevice,
                                               SOAPY_SDR_ABI_VERSION);
}

sdrx::SoapySourceSettings mockSettings(const std::string& profile = "full") {
    sdrx::SoapySourceSettings settings;
    settings.deviceArgs = "driver=sdrx_test,profile=" + profile;
    settings.sampleRate = 30720000;
    settings.centerFrequency = 100000043;
    return settings;
}

} // namespace
#endif

using namespace sdrx;

TEST_CASE("RTL gain steps use the signed tuner range, not the normalized total", "[soapy][gain]") {
    SoapyGainStage stage{"TUNER", {-9.9,19.7,0.}, {}};
    stage.readTenths("-99,-73,-65,-63,-60,-58,-54,58,61,63,65,67,68,70,71,179,181,182,184,186,188,191,197");
    REQUIRE(stage.steps.size() == 23);
    CHECK(stage.steps.front() == -9.9);
    CHECK(stage.steps[21] == 19.1);
    CHECK(stage.steps.back() == 19.7);
    for (const auto* invalid : {"", "-99,,197", "-99,-99,197", "-99,197,", "0,197", "-99,198",
                                "-99,60x,197", "-99,2147483648,197", "-99,63,62,197"}) {
        stage.readTenths(invalid);
        CHECK(stage.steps.empty());
    }
}

TEST_CASE("Receiver has no hardware readback for a generated source", "[engine][soapy]") {
    ReceiverEngine engine(std::make_unique<DemoSource>(DemoMode::NfmTone, 240000, false), {}, {}, nullptr);
    REQUIRE_FALSE(engine.deviceSettings().has_value());
}

TEST_CASE("Soapy sample rate metadata distinguishes discrete and continuous choices", "[soapy]") {
    SoapyCapabilities capabilities;
    capabilities.known = true;
    SECTION("Missing metadata leaves validation to the driver") {
        REQUIRE(capabilities.supportsSampleRate(30720000));
        REQUIRE_FALSE(capabilities.supportsSampleRate(std::numeric_limits<double>::quiet_NaN()));
        REQUIRE_FALSE(capabilities.supportsSampleRate(std::numeric_limits<double>::infinity()));
        REQUIRE_FALSE(capabilities.supportsSampleRate(100000001));
        REQUIRE_FALSE(capabilities.supportsSampleRate(-1));
    }
    SECTION("Discrete rate lists reject unlisted rates") {
        capabilities.sampleRates = {6000000, 10000000};
        REQUIRE(capabilities.supportsSampleRate(6000000));
        REQUIRE(capabilities.supportsSampleRate(10000000));
        REQUIRE_FALSE(capabilities.supportsSampleRate(8000000));
        REQUIRE_FALSE(capabilities.supportsSampleRate(10000001));
    }
    SECTION("Ranges allow custom values between suggested presets") {
        capabilities.sampleRates = {1000000, 10000000};
        capabilities.sampleRateRanges = {{1000000, 61440000, 0}};
        REQUIRE(capabilities.supportsSampleRate(30720000));
        REQUIRE_FALSE(capabilities.supportsSampleRate(70000000));
    }
    SECTION("Stepped ranges reject unsupported fractional steps") {
        capabilities.sampleRateRanges = {{1000000, 5000000, 1000000}};
        REQUIRE(capabilities.supportsSampleRate(1000000));
        REQUIRE(capabilities.supportsSampleRate(3000000));
        REQUIRE(capabilities.supportsSampleRate(5000000));
        REQUIRE_FALSE(capabilities.supportsSampleRate(3500000));
        REQUIRE_FALSE(capabilities.supportsSampleRate(5000010));
    }
}

#if defined(SDRX_HAS_SOAPY) && SDRX_HAS_SOAPY
TEST_CASE("Explicit driver defaults leave RX stream arguments empty including with software decimation",
          "[soapy][rtl-buffer]") {
    registerMockDevice();
    auto settings = mockSettings("rtl");
    SECTION("FC0013 low rate") { settings.sampleRate = 240000; }
    SECTION("FC0013 wideband") { settings.sampleRate = 2048000; }
    SECTION("software decimation") {
        settings.sampleRate = 2400000;
        settings.decimation = 8;
    }
    SECTION("other Soapy drivers") { settings = mockSettings(); }
    const auto setups = mockStreamSetups;
    SoapySource source(settings);
    REQUIRE(source.isOpen());
    REQUIRE(mockStreamSetups == setups + 1);
    CHECK(mockStreamArgs.empty());
}

TEST_CASE("RX buffer arguments honor transport units and driver restrictions", "[soapy][rx-buffers]") {
    registerMockDevice();
    SECTION("Automatic calculations use pre-decimation RTL rate and aligned sizes") {
        auto s = mockSettings("rtl");
        s.sampleRate = 2400000; s.decimation = 8;
        s.buffers.mode = RxBufferMode::Automatic;
        SoapySource source(s);
        REQUIRE(source.isOpen());
        CHECK(mockStreamArgs == SoapySDR::Kwargs{{"bufflen","38400"}});
        CHECK(source.capabilities().buffers.intervalMs == Catch::Approx(8.).margin(.001));
        CHECK(source.capabilities().buffers.autoSize(240000) == 4096);
    }
    SECTION("Separate serial numbers select separate settings, including an explicit opt-out") {
        RxBufferProfiles saved{{"rtlsdr/id/A", {RxBufferMode::Manual, 65536, 8}},
                               {"rtlsdr/id/B", {RxBufferMode::Driver}}};
        for (const auto& serial : {"A", "B", "C"}) {
            auto s = mockSettings("rtl");
            s.sampleRate = 2048000;
            s.deviceArgs += std::string(",serial=") + serial;
            SoapySource source(s, &saved);
            REQUIRE(source.isOpen());
            if (*serial == 'A') CHECK(mockStreamArgs == SoapySDR::Kwargs{{"bufflen","65536"},{"buffers","8"}});
            if (*serial == 'B') CHECK(mockStreamArgs.empty());
            if (*serial == 'C') CHECK(mockStreamArgs == SoapySDR::Kwargs{{"bufflen","32768"}});
        }
    }
    SECTION("Incompatible saved profile falls back without passing invalid values") {
        auto s = mockSettings("rtl"); s.sampleRate = 1024000; s.deviceArgs += ",serial=D";
        RxBufferProfiles saved{{"rtlsdr/id/D", {RxBufferMode::Manual, 12289, 15}}};
        SoapySource source(s, &saved);
        REQUIRE(source.isOpen());
        CHECK(source.capabilities().buffers.fallback);
        CHECK(mockStreamArgs.empty());
    }
    SECTION("Count-only driver receives no size") {
        auto s = mockSettings("count_only"); s.buffers = {RxBufferMode::Manual, 0, 12};
        SoapySource source(s);
        REQUIRE(source.isOpen());
        CHECK_FALSE(source.capabilities().buffers.automatic());
        CHECK(mockStreamArgs == SoapySDR::Kwargs{{"buffers","12"}});
    }
    SECTION("Lime-style sample field honors discrete choices and stepped ranges") {
        auto s = mockSettings("samples"); s.sampleRate = 6000000; s.buffers.mode = RxBufferMode::Automatic;
        SoapySource source(s);
        REQUIRE(source.isOpen());
        CHECK(mockStreamArgs == SoapySDR::Kwargs{{"bufferLength","32768"}});
        CHECK_FALSE(source.capabilities().buffers.length.accepts(5000));
        CHECK_FALSE(source.capabilities().buffers.length.accepts(8192));
    }
    SECTION("bladeRF buflen counts samples with a 1024-sample stride") {
        auto s = mockSettings("blade"); s.sampleRate = 6000000; s.buffers.mode = RxBufferMode::Automatic;
        SoapySource source(s);
        REQUIRE(source.isOpen());
        CHECK(mockStreamArgs == SoapySDR::Kwargs{{"buflen","48128"}});
        CHECK_FALSE(source.capabilities().buffers.bytes);
    }
    SECTION("Pluto accepts an IIO length even if stream metadata is empty") {
        auto s = mockSettings("pluto"); s.buffers = {RxBufferMode::Manual, 16384, 0};
        SoapySource source(s);
        REQUIRE(source.isOpen());
        CHECK(mockStreamArgs == SoapySDR::Kwargs{{"bufflen","16384"}});
        CHECK_FALSE(source.capabilities().buffers.bytes);
    }
    SECTION("An unknown byte format permits manual entry without a timing claim") {
        auto s = mockSettings("raw_bytes"); s.buffers = {RxBufferMode::Manual, 8192, 0};
        SoapySource source(s);
        REQUIRE(source.isOpen());
        CHECK_FALSE(source.capabilities().buffers.automatic());
        CHECK(source.capabilities().buffers.intervalMs == 0.);
    }
    SECTION("Unsupported controls, misalignment and excessive allocations never reach setupStream") {
        const auto before = mockStreamSetups;
        auto s = mockSettings("rtl"); s.sampleRate = 2048000;
        for (auto request : {RxBufferSettings{RxBufferMode::Manual, 4097, 0},
                             RxBufferSettings{RxBufferMode::Manual, 2097152, 0},
                             RxBufferSettings{RxBufferMode::Manual, 32768, 65}}) {
            s.buffers = request;
            CHECK_FALSE(SoapySource(s).isOpen());
        }
        s = mockSettings("count_only"); s.buffers.mode = RxBufferMode::Automatic;
        CHECK_FALSE(SoapySource(s).isOpen());
        CHECK(before == mockStreamSetups);
    }
    SECTION("Unavailable metadata and remote receivers keep their driver defaults") {
        const RxBufferProfiles saved;
        for (auto s : {mockSettings("unavailable"), mockSettings("rtl,remote=localhost")}) {
            if (s.deviceArgs.find("profile=rtl") != std::string::npos) s.sampleRate = 2048000;
            SoapySource source(s, &saved);
            REQUIRE(source.isOpen());
            CHECK_FALSE(source.capabilities().buffers.available());
            CHECK(mockStreamArgs.empty());
        }
    }
}

TEST_CASE("Driver overflow breaks the FFT and IQ history even with preroll disabled", "[soapy][engine][fft]") {
    registerMockDevice();
    auto settings = mockSettings("overflow");
    settings.sampleRate = 6000000;
    auto source = std::make_unique<SoapySource>(settings);
    REQUIRE(source->isOpen());
    std::promise<float> firstPeak;
    auto first = firstPeak.get_future();
    ReceiverEngine engine(std::move(source), {128, WindowType::Rectangular, 0.f}, {}, nullptr);
    engine.enableHistory(true);
    engine.setFrameCallback([&](auto frame) {
        if (frame->sequence == 1) firstPeak.set_value(frame->peakDb);
    });
    REQUIRE(engine.start(false));
    REQUIRE(first.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
    REQUIRE(first.get() == Catch::Approx(20. * std::log10(.125)).margin(.0001));
    const auto stats = engine.stats();
    REQUIRE(stats.sourceOverflows == 1);
    REQUIRE(stats.samplesDropped == 0); // The driver supplies no sample count.
    REQUIRE(stats.spectrumFrames == 1);
    REQUIRE(engine.snapshotHistory().iq.size() == 202);
    engine.stop();
}

TEST_CASE("Hardware clock jumps reset software decimators before the first new sample","[soapy][gaps]") {
    registerMockDevice();
    auto settings=mockSettings("jump"); settings.decimation=4;
    SoapySource source(settings); REQUIRE(source.start());
    std::array<cf32,128> block;
    REQUIRE(source.read(block.data(),block.size())==26);
    REQUIRE(std::abs(block[25])>.01);
    const auto count=source.read(block.data(),block.size());
    REQUIRE(count==26);
    auto gap=source.lastReadGap();
    REQUIRE(gap);
    CHECK(gap->has(Gap::Clock));
    CHECK(gap->samples==6);
    CHECK_FALSE(gap->unknown);
    CHECK(std::all_of(block.begin(),block.begin()+count,[](cf32 x){return x==cf32{};}));
    source.stop();
}

TEST_CASE("Soapy block clocks follow the driver flag and the phase and delay of software decimation", "[soapy][recording]") {
    registerMockDevice();
    for (unsigned factor : {1u, 4u}) {
        auto settings=mockSettings(); settings.decimation=factor;
        SoapySource source(settings); REQUIRE(source.start());
        std::array<cf32,128> samples;
        const double adcRate=source.info().sampleRate*factor;
        const int delay=31*int(factor-1);
        for(unsigned i=0;i<3;++i) {
            REQUIRE(source.read(samples.data(),samples.size())>0);
            if(i==2) { REQUIRE_FALSE(source.lastReadTimeNs()); continue; }
            const int first=int((factor - (i*101)%factor)%factor);
            const auto stamp=123456789000LL+std::llround(i*101.e9/adcRate)+std::llround((first-delay)*1.e9/adcRate);
            REQUIRE(source.lastReadTimeNs()==stamp);
        }
        source.stop();
    }
}

TEST_CASE("Soapy uses the selected primary and reference in one stream and arms PPS only while stopped", "[workflows][soapy]") {
    registerMockDevice(); auto settings=mockSettings("dual"); auto& f=settings.frontend;
    f.channel=1; f.referenceChannel=0; f.clockSource="external"; f.timeSource="gpsdo";
    SoapySource source(settings); INFO(source.error()); REQUIRE(source.isOpen());
    const std::vector<size_t> expected{1,0}; REQUIRE(mockChannels==expected);
    REQUIRE(source.capabilities().currentClock=="external"); REQUIRE(source.capabilities().currentTime=="gpsdo");
    mockPps=-1; REQUIRE(source.setNextPps(123456000000000LL)); REQUIRE(mockPps==123456000000000LL);
    REQUIRE(source.start()); REQUIRE_FALSE(source.setNextPps(0)); REQUIRE(mockPps==123456000000000LL);
    std::array<cf32,128> data; for(int j=0;j<20;++j) REQUIRE(source.read(data.data(),data.size())==101);
    REQUIRE(std::abs(data[100])<.001f); REQUIRE_FALSE(source.lastReadTimeNs());
    REQUIRE_FALSE(source.setCenterFrequency(source.info().centerFrequency+1e6)); source.stop();
    auto other=mockSettings(); other.frontend.referenceChannel=1; REQUIRE_FALSE(SoapySource(other).isOpen());
    auto single=mockSettings(); SoapySource basic(single); REQUIRE_FALSE(basic.setNextPps(0));
}

TEST_CASE("Soapy hardware without gain control opens without a gain setter", "[soapy]") {
    registerMockDevice();
    SoapySource source(mockSettings("no_gain"));
    INFO(source.error());
    REQUIRE(source.isOpen());
    REQUIRE_FALSE(source.capabilities().gainSupported);
    REQUIRE_FALSE(source.setGain(0));
    REQUIRE_FALSE(source.lastError().empty());
}

TEST_CASE("Soapy capability query reads device metadata without establishing a stream", "[soapy]") {
    registerMockDevice();
    const int streamSetupsBefore = mockStreamSetups;
    std::string error;
    const auto capabilities = SoapySource::queryCapabilities("driver=sdrx_test,profile=full", &error);
    REQUIRE(error.empty());
    REQUIRE(capabilities.known);
    REQUIRE(capabilities.gainSupported);
    REQUIRE(capabilities.agcSupported);
    REQUIRE(capabilities.ppmSupported);
    REQUIRE(capabilities.gainMinimum == Catch::Approx(-6));
    REQUIRE(capabilities.gainMaximum == Catch::Approx(48));
    REQUIRE(capabilities.gainStep == Catch::Approx(0.5));
    REQUIRE(capabilities.supportsSampleRate(30720000));
    REQUIRE_FALSE(capabilities.supportsSampleRate(3200000));
    REQUIRE(mockStreamSetups == streamSetupsBefore);
    REQUIRE(liveMockDevices == 0);

    const auto basic = SoapySource::queryCapabilities("driver=sdrx_test,profile=basic", &error);
    REQUIRE(error.empty());
    REQUIRE(basic.known);
    REQUIRE_FALSE(basic.agcSupported);
    REQUIRE_FALSE(basic.ppmSupported);
    REQUIRE(liveMockDevices == 0);
}

TEST_CASE("Soapy capability errors do not masquerade as supported hardware", "[soapy]") {
    registerMockDevice();
    std::string error;
    const auto unavailable = SoapySource::queryCapabilities("driver=sdrx_test_missing_driver", &error);
    REQUIRE_FALSE(unavailable.known);
    REQUIRE_FALSE(error.empty());
    REQUIRE(liveMockDevices == 0);
}

TEST_CASE("Soapy opens high-rate devices and reports actual driver settings", "[soapy]") {
    registerMockDevice();
    auto settings = mockSettings();
    settings.gain = 99;
    settings.frequencyCorrection = 1.7;
    SoapySource source(settings);
    INFO(source.error());
    REQUIRE(source.isOpen());
    REQUIRE(source.info().sampleRate == Catch::Approx(30719984));
    REQUIRE(source.info().centerFrequency == Catch::Approx(100000000));
    REQUIRE(source.settings().sampleRate == Catch::Approx(30719984));
    REQUIRE(source.settings().gain == Catch::Approx(48));
    REQUIRE(source.settings().frequencyCorrection == Catch::Approx(2));
    REQUIRE(source.capabilities().known);

    REQUIRE(source.setGain(20.3));
    REQUIRE(source.settings().gain == Catch::Approx(20.5));
    REQUIRE_FALSE(source.setGain(48.5));
    REQUIRE(source.settings().gain == Catch::Approx(20.5));
    REQUIRE(source.setFrequencyCorrection(-1.7));
    REQUIRE(source.settings().frequencyCorrection == Catch::Approx(-2));
}

TEST_CASE("Soapy admits only actual centers fitting the requested passband", "[engine][soapy]") {
    registerMockDevice();
    auto hw=std::make_unique<SoapySource>(mockSettings());
    REQUIRE(hw->isOpen());
    ReceiverEngine engine(std::move(hw),{},{},nullptr);
    double committed=0;
    auto commit=[&](double hz){ committed=hz; };
    SoapyRetune limits{145000020.,145000050.};
    REQUIRE_FALSE(engine.setCenterFrequency(145000023.,limits,commit));
    REQUIRE(committed==0);
    REQUIRE(engine.sourceInfo().centerFrequency==100000000.);
    limits.minimum=145000000.;
    REQUIRE(engine.setCenterFrequency(145000023.,limits,commit));
    REQUIRE(committed==145000000.);
    REQUIRE(engine.deviceSettings()->centerFrequency==committed);
}

TEST_CASE("Receiver copies actual quantized hardware settings after controls", "[engine][soapy]") {
    registerMockDevice();
    auto source = std::make_unique<SoapySource>(mockSettings());
    INFO(source->error());
    REQUIRE(source->isOpen());
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    const auto initial = engine.deviceSettings();
    REQUIRE(initial.has_value());
    REQUIRE(initial->sampleRate == Catch::Approx(30719984));
    REQUIRE(initial->gain == Catch::Approx(20));
    REQUIRE(engine.setGain(20.3));
    REQUIRE(engine.setFrequencyCorrection(-1.7));
    REQUIRE(engine.setAutomaticGain(true));
    const auto actual = engine.deviceSettings();
    REQUIRE(actual.has_value());
    REQUIRE(actual->gain == Catch::Approx(20.5));
    REQUIRE(actual->frequencyCorrection == Catch::Approx(-2));
    REQUIRE(actual->automaticGain);
    // The UI owns a stable copy, not a reference mutated by later controls.
    REQUIRE(initial->gain == Catch::Approx(20));
    REQUIRE(initial->frequencyCorrection == Catch::Approx(0));
    REQUIRE_FALSE(initial->automaticGain);
}

TEST_CASE("Soapy unsupported hardware controls remain explicit failures", "[soapy]") {
    registerMockDevice();
    auto settings = mockSettings("basic");
    SECTION("Zero correction and manual gain allow unsupported controls") {
        SoapySource source(settings);
        REQUIRE(source.isOpen());
        REQUIRE_FALSE(source.setAutomaticGain(true));
        REQUIRE_FALSE(source.lastError().empty());
        REQUIRE_FALSE(source.setFrequencyCorrection(1));
        REQUIRE_FALSE(source.lastError().empty());
    }
    SECTION("Unsupported AGC is rejected during open") {
        settings.automaticGain = true;
        SoapySource source(settings);
        REQUIRE_FALSE(source.isOpen());
        REQUIRE_FALSE(source.error().empty());
    }
    SECTION("Unsupported PPM is rejected during open") {
        settings.frequencyCorrection = 1;
        SoapySource source(settings);
        REQUIRE_FALSE(source.isOpen());
        REQUIRE_FALSE(source.error().empty());
    }
    SECTION("Unsupported sampling rate is rejected before stream setup") {
        settings.sampleRate = 3200000;
        const int before = mockStreamSetups;
        SoapySource source(settings);
        REQUIRE_FALSE(source.isOpen());
        REQUIRE_FALSE(source.error().empty());
        REQUIRE(mockStreamSetups == before);
    }
}

TEST_CASE("Soapy enumeration passes explicit selectors through the driver API", "[soapy]") {
    registerMockDevice();
    std::string error;
    const auto devices = SoapySource::enumerate(&error,
        "driver=sdrx_test,remote=mock.invalid:55132,remote:driver=rtlsdr,serial=abc123");
    REQUIRE(error.empty());
    REQUIRE(devices.size() == 1);
    REQUIRE(lastEnumerationArguments.at("remote") == "mock.invalid:55132");
    REQUIRE(lastEnumerationArguments.at("remote:driver") == "rtlsdr");
    REQUIRE(lastEnumerationArguments.at("serial") == "abc123");
    const auto roundTrip = SoapySDR::KwargsFromString(devices.front().args);
    REQUIRE(roundTrip.at("remote") == "mock.invalid:55132");
    REQUIRE(roundTrip.at("remote:driver") == "rtlsdr");
    REQUIRE(roundTrip.at("serial") == "abc123");
}

TEST_CASE("RTL options use advertised driver keys and actual readback", "[soapy][receiver-options]") {
    registerMockDevice();
    auto settings = mockSettings();
    settings.directSampling = 0;
    settings.rtlAgc = true;
    settings.offsetTuning = true;
    settings.biasTee = true;
    auto source = std::make_unique<SoapySource>(settings);
    INFO(source->error());
    REQUIRE(source->isOpen());
    REQUIRE(source->capabilities().directSamplingSupported);
    REQUIRE(source->capabilities().rtlAgcSupported);
    REQUIRE(source->capabilities().offsetTuningSupported);
    REQUIRE(source->capabilities().biasTeeSupported);
    REQUIRE(source->settings().directSampling == 0);
    REQUIRE(source->settings().rtlAgc);
    REQUIRE(source->settings().offsetTuning);
    REQUIRE(source->settings().biasTee);
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    REQUIRE(engine.setDeviceOption("direct_samp", "1"));
    REQUIRE_FALSE(engine.deviceSettings()->offsetTuning);
    REQUIRE_FALSE(engine.setDeviceOption("offset_tune", "true"));
    REQUIRE(engine.setDeviceOption("rtl_agc", "false")); // maps to SoapyRTLSDR digital_agc.
    REQUIRE(engine.setDeviceOption("offset_tune", "false"));
    REQUIRE(engine.setDeviceOption("biastee", "false"));
    const auto actual = engine.deviceSettings();
    REQUIRE(actual.has_value());
    REQUIRE(actual->directSampling == 1);
    REQUIRE_FALSE(actual->rtlAgc);
    REQUIRE_FALSE(actual->offsetTuning);
    REQUIRE_FALSE(actual->biasTee);
    REQUIRE_FALSE(engine.setDeviceOption("direct_samp", "3"));
    REQUIRE_FALSE(engine.setDeviceOption("biastee", "yes"));
    REQUIRE_FALSE(engine.setDeviceOption("unknown", "true"));
    REQUIRE(engine.deviceSettings()->directSampling == 1);
    REQUIRE_FALSE(engine.deviceSettings()->biasTee);
}

TEST_CASE("Unsupported RTL options remain unavailable on other hardware", "[soapy][receiver-options]") {
    registerMockDevice();
    SoapySource source(mockSettings("basic"));
    REQUIRE(source.isOpen()); // Disabled defaults do not call unsupported setters.
    REQUIRE_FALSE(source.capabilities().directSamplingSupported);
    REQUIRE_FALSE(source.capabilities().rtlAgcSupported);
    REQUIRE_FALSE(source.capabilities().offsetTuningSupported);
    REQUIRE_FALSE(source.capabilities().biasTeeSupported);
    for (const auto* key : {"direct_samp", "rtl_agc", "offset_tune", "biastee"}) {
        CAPTURE(key);
        REQUIRE_FALSE(source.setDeviceOption(key, "1"));
        REQUIRE_FALSE(source.lastError().empty());
    }
    auto requested = mockSettings("basic");
    requested.biasTee = true;
    SoapySource rejected(requested);
    REQUIRE_FALSE(rejected.isOpen());
}

TEST_CASE("Converter shift preserves RF coordinates and rejects impossible device tuning", "[soapy][receiver-options]") {
    registerMockDevice();
    auto requested = mockSettings();
    requested.centerFrequency = 7000043.0;
    requested.frequencyShift = -125000000.0;
    auto source = std::make_unique<SoapySource>(requested);
    INFO(source->error());
    REQUIRE(source->isOpen());
    REQUIRE(source->info().centerFrequency == Catch::Approx(7000000.0));
    REQUIRE(source->settings().frequencyShift == Catch::Approx(-125000000.0));
    REQUIRE(source->setCenterFrequency(7100080.0));
    REQUIRE(source->info().centerFrequency == Catch::Approx(7100100.0));
    ReceiverEngine engine(std::move(source), {}, {}, nullptr);
    REQUIRE(engine.setFrequencyShift(-100000000.0));
    REQUIRE(engine.sourceInfo().centerFrequency == Catch::Approx(7100100.0));
    REQUIRE(engine.deviceSettings()->frequencyShift == Catch::Approx(-100000000.0));
    REQUIRE_FALSE(engine.setFrequencyShift(20000000.0)); // Negative hardware LO.
    REQUIRE_FALSE(engine.setFrequencyShift(std::numeric_limits<double>::quiet_NaN()));
    REQUIRE(engine.deviceSettings()->frequencyShift == Catch::Approx(-100000000.0));
    REQUIRE(engine.sourceInfo().centerFrequency == Catch::Approx(7100100.0));
    REQUIRE(engine.setFrequencyShift(0.0));
    REQUIRE(engine.sourceInfo().centerFrequency == Catch::Approx(7100100.0));
}
#endif
