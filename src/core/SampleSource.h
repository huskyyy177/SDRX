#pragma once

#include "core/Types.h"
#include "core/RecordingTimeline.h"
#include "core/IqSampleFormat.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace sdrx {

struct RecordedRfAnchor {
    double ppm = 0;
    std::uint64_t sampleStart = 0, blockOffset = 0;
    std::optional<std::int64_t> deviceTimeNs;
};

struct SourceInfo {
    std::string name;
    std::string type;
    double sampleRate = 240000.0;
    double centerFrequency = 100.0e6;
    // Provenance, never a request to process the samples again.
    std::optional<IqProcessing> recordedIqProcessing{};
    std::optional<RecordedRfAnchor> recordedRf{};
};

class ISampleSource {
public:
    virtual ~ISampleSource() = default;
    virtual const SourceInfo& info() const = 0;
    virtual SourceInfo streamInfo() const { return info(); }
    // Negotiated sources publish their final rate before making samples readable.
    virtual double streamSampleRate() const { return info().sampleRate; }
    // The LO that belongs to the last successful read, independent of later tune updates.
    virtual double lastReadCenterFrequency() const { return info().centerFrequency; }
    // Device time for sample zero of the last returned block, when supplied.
    virtual std::optional<std::int64_t> lastReadTimeNs() const { return std::nullopt; }
    // Zero means no samples yet, or endOfStream(); negative means failure.
    virtual std::ptrdiff_t read(cf32* dst, std::size_t maxSamples) = 0;
    virtual std::ptrdiff_t readBlock(cf32* dst,std::size_t maxSamples) { return read(dst,maxSamples); }
    virtual bool playback() const { return false; }
    virtual std::optional<RfBlockState> recordedAt(double) const { return {}; }
    virtual std::optional<RfBlockState> lastRecordedState() const {return {};}
    virtual bool start(std::string* error = nullptr) { (void)error; return true; }
    // Callable concurrently with read(). Must promptly release any blocking wait.
    virtual void requestStop() {}
    virtual void stop() {}
    virtual void rewind() {}
    // Seeking runs with the engine stopped; configuration is serialized with read().
    virtual bool setPlaybackLoop(bool) { return false; }
    virtual bool seek(double seconds) { (void)seconds; return false; }
    virtual double positionSeconds() const { return 0.0; }
    virtual double durationSeconds() const { return 0.0; }
    virtual bool endOfStream() const { return false; }
    // Queried concurrently with source I/O. Local synchronous sources are ready after start().
    virtual bool ready() const { return true; }
    virtual std::uint64_t droppedSamples() const { return 0; }
    // nullopt selects legacy counter-based detection. An empty value means the
    // current read is continuous even if the producer has already lost later IQ.
    virtual std::optional<SampleGap> lastReadGap() const { return std::nullopt; }
    virtual InputLoss inputLoss() const { return {}; }
    virtual TuneStatus tuneStatus() const {return {};}
    // Some drivers report a gap without revealing how many samples were lost.
    virtual std::uint64_t overflowEvents() const { return 0; }
    virtual double frequencyCorrectionPpm() const { return 0.0; }
    virtual std::string lastError() const { return {}; }
    virtual bool setCenterFrequency(double hz) { (void)hz; return false; }
    virtual bool setGain(double db) { (void)db; return false; }
    virtual bool setFrequencyCorrection(double ppm) { (void)ppm; return false; }
    virtual bool setAutomaticGain(bool enabled) { (void)enabled; return false; }
};

class SourcePacer {
public:
    void reset();
    void cancel();
    bool cancelled() const { return cancelled_.load(std::memory_order_acquire); }
    bool wait(std::size_t count, double sampleRate, bool enabled);
private:
    std::atomic<bool> cancelled_{false};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::chrono::steady_clock::time_point began_{};
    std::uint64_t emitted_ = 0;
    bool started_ = false;
};

enum class DemoMode { NfmTone, AmTone, WfmTone, UsbTone, LsbTone, CwTone, MultiSignal };
inline constexpr double kDemoReferenceHz = 100'000'000.0;
inline constexpr double kDemoVoiceOffsetHz = 25'000.0;

class DemoSource final : public ISampleSource {
public:
    explicit DemoSource(DemoMode mode = DemoMode::NfmTone, double sampleRate = 240000.0, bool paced = true);
    const SourceInfo& info() const override { return info_; }
    std::ptrdiff_t read(cf32* dst, std::size_t maxSamples) override;
    bool start(std::string* error = nullptr) override;
    void requestStop() override { pacer_.cancel(); }
    void rewind() override;
    bool setCenterFrequency(double hz) override;
private:
    float nextUniform();
    SourceInfo info_;
    DemoMode mode_;
    bool paced_;
    double sampleRate_;
    double carrierPhase_ = 0.0;
    double loPhase_ = 0.0;
    std::uint64_t generated_ = 0;
    std::uint32_t rng_ = 0x9e3779b9u;
    SourcePacer pacer_;
};

enum class WavMediaHint { TaggedIq, LikelyIq, LikelyAudio, Uncertain };

class WavIqSource final : public ISampleSource {
public:
    std::optional<RfBlockState> recordedAt(double seconds) const override {
        return rfAt(timeline_,std::uint64_t(seconds*sampleRate_),sampleRate_);
    }
    explicit WavIqSource(std::filesystem::path path, bool loop = true, bool paced = true, unsigned pair = 0);
    WavMediaHint mediaHint();
    unsigned channelPairs() const { return channels_ / 2; }
    const SourceInfo& info() const override { return info_; }
    std::ptrdiff_t read(cf32* dst, std::size_t maxSamples) override;
    bool start(std::string* error = nullptr) override;
    void requestStop() override { pacer_.cancel(); }
    void rewind() override;
    std::ptrdiff_t readBlock(cf32* dst,std::size_t maxSamples) override;
    bool playback() const override { return true; }
    std::optional<RfBlockState> lastRecordedState() const override {return replay_.state;}
    std::optional<SampleGap> lastReadGap() const override {return replay_.gap;}
    std::optional<std::int64_t> lastReadTimeNs() const override {return replay_.state ? replay_.state->deviceTimeNs : std::nullopt;}
    bool setPlaybackLoop(bool enabled) override { loop_ = enabled; return true; }
    bool seek(double seconds) override;
    double positionSeconds() const override;
    double durationSeconds() const override;
    bool endOfStream() const override { return eof_.load(std::memory_order_acquire); }
    std::string lastError() const override { return error_; }
    bool setCenterFrequency(double hz) override;
    bool isOpen() const { return open_; }
    const std::string& error() const { return error_; }
private:
    bool parseHeader();
    PlaybackEvents replay_;
    bool seekFrame(std::uint64_t position);
    bool decode(const std::uint8_t* raw, std::size_t frames, cf32* dst);
    std::filesystem::path path_;
    SourceInfo info_;
    bool loop_;
    bool paced_;
    bool open_ = false;
    std::string error_;
    std::ifstream file_;
    std::uint64_t dataOffset_ = 0;
    std::uint64_t dataBytes_ = 0;
    std::uint64_t dataRemaining_ = 0;
    unsigned pair_ = 0;
    RecordingTimeline timeline_;
    bool taggedIq_ = false;
    const IqSampleFormat* codec_ = nullptr;
    unsigned channels_ = 2;
    unsigned bitsPerSample_ = 16;
    unsigned bytesPerFrame_ = 4;
    unsigned format_ = 1;
    double sampleRate_ = 240000.0;
    std::atomic<std::uint64_t> positionFrames_{0};
    std::atomic<bool> eof_{false};
    SourcePacer pacer_;
    std::vector<std::uint8_t> scratch_;
};

// Interleaved I,Q samples. Signed integers are normalized by 2^(bits-1);
// unsigned bytes are centered at 127.5 and normalized by 128.
struct RawIqSettings {
    double sampleRate = 240000.0;
    double centerFrequency = 100.0e6;
    std::string format = "cf32_le"; // cf32_le, ci16_le, ci8, cu8
    std::uint64_t dataOffsetBytes = 0;
    std::uint64_t trailingBytes = 0;
    bool sdrangelContainer = false;
    unsigned channels = 1, channel = 0;
    RecordingTimeline timeline;
    std::optional<RecordedRfAnchor> legacyAnchor;
    std::optional<std::int64_t> captureUtcNs;
};

// SDRangel FileRecord header (little endian, CRC-32 over the first 28 bytes).
bool readSdrIqHeader(const std::filesystem::path& path, RawIqSettings& settings, std::string& error);

class RawIqSource final : public ISampleSource {
public:
    std::optional<RfBlockState> recordedAt(double seconds) const override {
        return rfAt(settings_.timeline,std::uint64_t(seconds*settings_.sampleRate),settings_.sampleRate);
    }
    RawIqSource(std::filesystem::path path, RawIqSettings settings, bool loop = true, bool paced = true);
    const SourceInfo& info() const override { return info_; }
    std::ptrdiff_t read(cf32* dst, std::size_t maxSamples) override;
    bool start(std::string* error = nullptr) override;
    void requestStop() override { pacer_.cancel(); }
    void rewind() override;
    std::ptrdiff_t readBlock(cf32* dst,std::size_t maxSamples) override;
    bool playback() const override { return true; }
    std::optional<RfBlockState> lastRecordedState() const override {return replay_.state;}
    std::optional<SampleGap> lastReadGap() const override {return replay_.gap;}
    std::optional<std::int64_t> lastReadTimeNs() const override {return replay_.state ? replay_.state->deviceTimeNs : std::nullopt;}
    bool setPlaybackLoop(bool enabled) override { loop_ = enabled; return true; }
    bool seek(double seconds) override;
    double positionSeconds() const override;
    double durationSeconds() const override;
    bool endOfStream() const override { return eof_.load(std::memory_order_acquire); }
    std::string lastError() const override { return error_; }
    bool setCenterFrequency(double hz) override;
    bool isOpen() const { return open_; }
    const std::string& error() const { return error_; }
    const RawIqSettings& settings() const { return settings_; }
private:
    bool openFile();
    PlaybackEvents replay_;
    bool seekFrame(std::uint64_t position);
    bool decode(const std::uint8_t* raw, std::size_t frames, cf32* dst);
    std::filesystem::path path_;
    RawIqSettings settings_;
    SourceInfo info_;
    bool loop_;
    bool paced_;
    bool open_ = false;
    std::string error_;
    std::ifstream file_;
    const IqSampleFormat* codec_ = nullptr;
    unsigned bytesPerFrame_ = 8;
    std::uint64_t dataBytes_ = 0;
    std::uint64_t dataRemaining_ = 0;
    std::atomic<std::uint64_t> positionFrames_{0};
    std::atomic<bool> eof_{false};
    SourcePacer pacer_;
    std::vector<std::uint8_t> scratch_;
};

} // namespace sdrx

