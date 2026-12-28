#pragma once

#include "core/Types.h"
#include "core/ReceiverTiming.h"
#include "core/Preroll.h"
#include "core/RecordingTimeline.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace sdrx {

enum class WavEncoding : unsigned { Pcm8 = 8, Pcm16 = 16, Float32 = 32 };

struct RecordingProgress {
    std::uint64_t bytes = 0;
    std::uint64_t droppedFrames = 0;
    double seconds = 0.0;
    std::uint64_t queueBytes=0,peakQueueBytes=0;
    double catchupMs=0;
    std::int64_t lastLossNs=0;
    std::uint64_t unknownGaps=0;
};

namespace wav_detail {
inline std::string timelineChunk(std::span<const RecordingEvent> events) {
    if (events.empty()) return {};
    auto payload=encodeTimeline(events);
    const auto length=payload.size();
    std::string chunk="sdre";
    for (unsigned i=0;i<4;++i) chunk.push_back(char((length>>(8*i))&255));
    chunk+=payload;
    if (length&1) chunk.push_back(0);
    return chunk;
}
// EBU Tech 3306: reserve the first chunk for ds64 so upgrading to RF64 never
// moves sample data. Keeping header generation separate permits boundary tests
// without allocating or writing gigabytes of samples.
inline std::uint64_t writeHeader(std::ostream& file, std::uint32_t rate, unsigned channels,
                                     double centerFrequency, std::uint64_t dataBytes,
                                     bool includeCenterMetadata,
                                     std::optional<IqProcessing> iqProcessing, WavEncoding encoding,
                                     const RfBlockState* rf = nullptr, std::uint64_t sampleStart = 0,
                                     std::uint64_t blockOffset = 0, std::uint64_t trailerBytes = 0) {
    const auto put = [&](std::uint64_t value, unsigned bytes) {
        for (unsigned b = 0; b < bytes; ++b) file.put(static_cast<char>((value >> (b * 8)) & 255u));
    };
    const bool hasCenter = channels == 2 && includeCenterMetadata;
    const bool hasProcessing = hasCenter && iqProcessing.has_value();
    const unsigned bits = static_cast<unsigned>(encoding);
    const unsigned frameBytes = channels * (bits / 8);
    const bool floatSamples = encoding == WavEncoding::Float32;
    const std::uint64_t dataOffset = 96 + (floatSamples ? 12 : 0) + (hasCenter ? (hasProcessing ? 24 : 16) : 0) + (rf ? 48 : 0);
    constexpr auto sentinel = std::numeric_limits<std::uint32_t>::max();
    if ((channels != 1 && channels != 2) || (bits != 8 && bits != 16 && bits != 32)
        || dataBytes > std::uint64_t(std::numeric_limits<std::streamoff>::max()) - dataOffset - (dataBytes & 1)) {
        file.setstate(std::ios::failbit); return 0;
    }
    const auto body=dataOffset+dataBytes+(dataBytes&1);
    if (trailerBytes>std::uint64_t(std::numeric_limits<std::streamoff>::max())-body) {
        file.setstate(std::ios::failbit); return 0;
    }
    const auto riffSize = body + trailerBytes - 8;
    const auto frames = dataBytes / frameBytes;
    const bool rf64 = riffSize >= sentinel;
    file.write(rf64 ? "RF64" : "RIFF", 4); put(rf64 ? sentinel : riffSize, 4); file.write("WAVE", 4);
    file.write(rf64 ? "ds64" : "JUNK", 4); put(28, 4);
    put(rf64 ? riffSize : 0, 8); put(rf64 ? dataBytes : 0, 8); put(rf64 ? frames : 0, 8); put(0, 4);
    file.write("fmt ", 4); put(16, 4); put(floatSamples ? 3 : 1, 2); put(channels, 2);
    put(rate, 4); put(std::uint64_t(rate) * frameBytes, 4); put(frameBytes, 2); put(bits, 2);
    if (floatSamples) { file.write("fact", 4); put(4, 4); put(rf64 ? sentinel : frames, 4); }
    // SDRX media type: little-endian uint32 version (1), kind (1 audio, 2 IQ).
    // This travels with every segment even when optional JSON is disabled or
    // separated from the recording. Channel count cannot distinguish stereo
    // audio from complex I/Q samples.
    file.write("sdrt", 4); put(8, 4); put(1, 4); put(hasCenter ? 2 : 1, 4);
    if (hasCenter) {
        // Keep the center frequency first for older readers. Extended IQ
        // metadata appends uint32 version (1) and uint32 processing flags.
        file.write("sdrx", 4); put(hasProcessing ? 16 : 8, 4);
        put(std::bit_cast<std::uint64_t>(centerFrequency), 8);
        if (hasProcessing) {
            put(1, 4);
            put((iqProcessing->correction ? 1u : 0u) | (iqProcessing->invertSpectrum ? 2u : 0u) | (iqProcessing->removeDc ? 4u : 0u), 4);
        }
    }
    if (rf) {
        file.write("sdrf", 4); put(40, 4);
        put(1, 4); put(rf->deviceTimeNs.has_value(), 4);
        put(std::bit_cast<std::uint64_t>(rf->ppm), 8); put(sampleStart, 8);
        put(static_cast<std::uint64_t>(rf->deviceTimeNs.value_or(0)), 8); put(blockOffset, 8);
    }
    file.write("data", 4); put(rf64 ? sentinel : dataBytes, 4);
    return dataOffset;
}

inline std::uint64_t writeFloatHeader(std::ostream& file, std::uint32_t rate, unsigned channels,
                                      double centerFrequency, std::uint64_t dataBytes,
                                      bool includeCenterMetadata = true,
                                      std::optional<IqProcessing> iqProcessing = std::nullopt) {
    return writeHeader(file, rate, channels, centerFrequency, dataBytes, includeCenterMetadata,
                       iqProcessing, WavEncoding::Float32);
}

// File creation is exclusive, including rotated files and metadata. An exists()
// check followed by truncating open would still overwrite a racing creator.
class ExclusiveFile {
public:
    ~ExclusiveFile() { close(); }
    bool open(const std::filesystem::path& path) {
        close();
#ifdef _WIN32
        int descriptor = -1;
        if (_wsopen_s(&descriptor, path.c_str(), _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY,
                     _SH_DENYWR, _S_IREAD | _S_IWRITE) != 0) return false;
        file_ = _wfdopen(descriptor, L"w+b");
        if (!file_) _close(descriptor);
#else
        const int descriptor = ::open(path.c_str(), O_CREAT | O_EXCL | O_RDWR, 0666);
        if (descriptor < 0) return false;
        file_ = fdopen(descriptor, "w+b");
        if (!file_) ::close(descriptor);
#endif
        if (file_) (void)std::setvbuf(file_, nullptr, _IONBF, 0);
        return file_ != nullptr;
    }
    bool isOpen() const { return file_ != nullptr; }
    std::size_t write(const void* data, std::size_t size) {
        return file_ ? std::fwrite(data, 1, size, file_) : 0;
    }
    bool rewind() {
        if (!file_) return false;
        std::clearerr(file_);
        return std::fseek(file_, 0, SEEK_SET) == 0;
    }
    bool seek(std::uint64_t offset) {
        if (!file_) return false;
#ifdef _WIN32
        return _fseeki64(file_,static_cast<__int64>(offset),SEEK_SET)==0;
#else
        return fseeko(file_,static_cast<off_t>(offset),SEEK_SET)==0;
#endif
    }
    bool flush() { return file_ && std::fflush(file_) == 0; }
    bool truncate(std::uint64_t bytes) {
        if (!flush()) return false;
#ifdef _WIN32
        return _chsize_s(_fileno(file_), bytes) == 0;
#else
        return ftruncate(fileno(file_), static_cast<off_t>(bytes)) == 0;
#endif
    }
    bool close() {
        if (!file_) return true;
        const bool ok = std::fclose(file_) == 0;
        file_ = nullptr;
        return ok;
    }
private:
    std::FILE* file_ = nullptr;
};

inline std::string pathUtf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}
inline std::string jsonString(const std::string& value) {
    std::string result = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') { result += '\\'; result += static_cast<char>(c); }
        else if (c < 32) { result += "\\u00"; result += hex[c >> 4]; result += hex[c & 15]; }
        else result += static_cast<char>(c);
    }
    result += '"';
    return result;
}
inline void boundUtf8(std::string& value, std::size_t maximumBytes) {
    if (value.size() <= maximumBytes) return;
    auto end = maximumBytes;
    while (end && (static_cast<unsigned char>(value[end]) & 0xc0u) == 0x80u) --end;
    value.resize(end);
}
inline std::string utcNow() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::ostringstream output;
    output << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return output.str();
}
} // namespace wav_detail

struct RecordingOptions {
    bool onSquelch = false;
    // Payload bytes per segment; zero keeps one RIFF/RF64 file. Rounded down to
    // complete frames (and never below one frame).
    std::uint64_t segmentBytes = 0;
    bool writeMetadata = true;
    double frequencyCorrectionPpm = 0.0;
    std::string sourceName;
    double tunedFrequencyHz = std::numeric_limits<double>::quiet_NaN();
    std::string audioRoute;
    double secondaryFrequencyHz = std::numeric_limits<double>::quiet_NaN();
    std::string secondaryDemodulation;
    std::string demodulation;
    // Processing performed by this capture, not a request to change replay
    // or a statement about the history of an imported input file.
    IqProcessing iqProcessing;
    bool recordRfBlocks = false;
    WavEncoding encoding = WavEncoding::Float32;
};

// Bounded asynchronous WAV writer. A slow/full disk stops the recording with an
// explicit error rather than blocking the receiver or silently dropping samples.
class WavRecorder {
public:
    ~WavRecorder() { stop(); }
    using PayloadLimit=std::function<std::size_t(std::size_t)>;
    WavRecorder()=default;
    explicit WavRecorder(PayloadLimit limit):payloadLimit_(std::move(limit)) {}
    WavRecorder(const WavRecorder&) = delete;
    WavRecorder& operator=(const WavRecorder&) = delete;

    // A finite center identifies I/Q. Omit it (NaN) for mono/stereo audio;
    // stereo audio carries an explicit audio marker, never an RF center chunk.
    bool start(const std::filesystem::path& path, double rate, unsigned channels,
               double centerFrequency = std::numeric_limits<double>::quiet_NaN(),
               const RecordingOptions& options = {}, std::deque<HistoryBlock> prefix = {}) {
        stop();
        {
            std::lock_guard lock(mutex_);
            error_.clear();head_=tail_=packets_=queuedBytes_=peakBytes_=0;catchupMs_=0;lastLossNs_=0;
            annotations_.clear(); annotationsOmitted_ = 0;
            lastControls_.clear(); controlUpdatesOmitted_ = 0;
            acceptedFrames_ = 0; droppedFrames_ = 0;unknownGaps_=0;lossAccounted_=false;
            if (!std::isfinite(rate) || rate < 1000.0 || rate > 100.0e6
                || (channels != 1 && channels != 2) || std::isinf(centerFrequency)
                || (std::isfinite(centerFrequency)
                    && (channels != 2 || centerFrequency < 0.0 || centerFrequency > 100.0e9))
                || !std::isfinite(options.frequencyCorrectionPpm)
                || (options.encoding != WavEncoding::Float32 && options.encoding != WavEncoding::Pcm8
                    && options.encoding != WavEncoding::Pcm16)) {
                error_ = "无效的录音采样率、声道或元数据"; return false;
            }
            inputRate_ = rate;
            rate_ = static_cast<std::uint32_t>(std::llround(rate));
            channels_ = channels;
            centerFrequency_ = centerFrequency;
            segmentRf_ = {centerFrequency, options.frequencyCorrectionPpm, std::nullopt};
            segmentBlockOffset_ = 0;
            timeline_.clear(); trailerBytes_=0;
            iqRecording_ = std::isfinite(centerFrequency);
            options_ = options;
            sigmf_ = iqRecording_ && path.extension() == ".sigmf-data";
            if (sigmf_) options_.writeMetadata = true;
            gateOpen_ = false;
            burstIndex_ = 0;
            burstStamp_.clear();
            frameBytes_ = channels * (static_cast<unsigned>(options.encoding) / 8);
            segmentBytes_ = options.segmentBytes == 0 ? 0
                : std::max<std::uint64_t>(frameBytes_, options.segmentBytes / frameBytes_ * frameBytes_);
            rootPath_ = path; segmentIndex_ = 1;
            startedUtc_ = wav_detail::utcNow();
            dataBytes_ = 0; segmentStartFrame_ = 0;
            bytesWritten_.store(0, std::memory_order_relaxed);
        }
        for (const auto& b:prefix) if (b.bytes.size()%8) {
            std::lock_guard lock(mutex_);error_="预录数据不是完整的采样帧";return false;
        }
        pool_=std::make_unique_for_overwrite<char[]>(capacity);
        queue_=std::make_unique<Packet[]>(packetLimit);
        if (!options.onSquelch && !openSegment()) return false;
        {
            std::lock_guard lock(mutex_);
            finishing_ = false;
            active_.store(true, std::memory_order_release);
        }
        std::uint64_t prefixFrames=0;
        for (const auto& b:prefix) prefixFrames+=b.bytes.size()/8;
        { std::lock_guard lock(mutex_); acceptedFrames_+=prefixFrames; }
        worker_ = std::thread([this, history=std::move(prefix)]() mutable { writeLoop(std::move(history)); });
        return true;
    }

    bool push(const float* samples, std::size_t count) {
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(float)) return false;
        return enqueue(samples, count, 0);
    }
    bool pushStereo(const float* samples, std::size_t count) {
        return enqueue(samples, count, 2);
    }
    bool pushGatedStereo(const float* samples, std::size_t count, bool open) {
        return enqueue(samples, count, 2, open);
    }
    bool gateOpen() const { return active() && gateOpen_.load(std::memory_order_relaxed); }
    bool push(const cf32* samples, std::size_t count) {
        static_assert(sizeof(cf32) == 2 * sizeof(float));
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(cf32)) return false;
        return enqueue(samples, count * 2, 2);
    }
    bool pushIq(const cf32* samples, std::size_t count, const RfBlockState& state) {
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(cf32)) return false;
        return enqueue(samples, count * 2, 2, true, state);
    }
    // Requests are attached to the next accepted input frame. This is an input
    // control timeline, not a claim about DSP latency or hardware settling time.
    void annotate(std::string event, std::string value) {
        std::lock_guard lock(mutex_);
        if (!active() || !options_.writeMetadata) return;
        constexpr std::size_t maximumAnnotations = 4096;
        if (annotations_.size() >= maximumAnnotations) { ++annotationsOmitted_; return; }
        wav_detail::boundUtf8(event, 256);
        wav_detail::boundUtf8(value, 2048);
        annotations_.push_back({acceptedFrames_, std::move(event), std::move(value)});
    }
    void finish() {
        { std::lock_guard lock(mutex_); active_.store(false, std::memory_order_release); finishing_ = true; }
        wake_.notify_all();
    }
    void stop() {
        finish();
        if (worker_.joinable()) worker_.join();
        queue_.reset();pool_.reset();
    }
    bool active() const { return active_.load(std::memory_order_acquire); }
    std::uint64_t bytesWritten() const { return bytesWritten_.load(std::memory_order_relaxed); }
    struct SegmentWindow {
        std::filesystem::path path;
        std::int64_t startMs,endMs;
    };
    std::deque<SegmentWindow> takeWindows() {
        std::lock_guard lock(mutex_);
        std::deque<SegmentWindow> ready;
        ready.swap(windows_);
        return ready;
    }
    RecordingProgress progress() const {
        std::lock_guard lock(mutex_);
        const auto bytes = bytesWritten();
        return {bytes,droppedFrames_,static_cast<double>(bytes/frameBytes_)/inputRate_,queuedBytes_,peakBytes_,catchupMs_,lastLossNs_,unknownGaps_};
    }
    std::string lastError() const { std::lock_guard lock(mutex_); return error_; }

private:
    struct Annotation { std::uint64_t frame; std::string event; std::string value; };
    using Clock = std::chrono::system_clock;
    struct Packet { std::size_t offset=0,bytes=0;unsigned channels=0;Clock::time_point opened{};std::optional<RfBlockState> rf; };
    static constexpr std::size_t capacity=16u<<20,packetLimit=4096;
    // Both the pre-trigger buffer and live acquisition supply interleaved CF32.
    // Keep the integer mapping inverse-compatible with the IQ file reader.
    void packIq(const char* src, std::size_t components, char* dst) const {
        for (std::size_t i = 0; i < components; ++i) {
            float value;
            std::memcpy(&value, src + i * sizeof(float), sizeof(value));
            value = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
            if (options_.encoding == WavEncoding::Pcm8) {
                *dst++ = static_cast<char>(std::min(255, static_cast<int>((value + 1.0f) * 128.0f)));
            } else {
                const auto bits = static_cast<std::uint16_t>(std::min(32767L, std::lround(value * 32768.0f)));
                *dst++ = static_cast<char>(bits & 255u);
                *dst++ = static_cast<char>(bits >> 8);
            }
        }
    }
    // Live input is copied once into the preallocated CF32/stereo byte ring.
    // The producer never packs samples or allocates a variable-length packet.
    bool enqueue(const void* samples,std::size_t count,unsigned inputChannels,bool open=true,std::optional<RfBlockState> rf={}) {
        if (!active()) return false;
        std::lock_guard lock(mutex_);
        if (!active()) return false;
        auto reject=[&](const char* reason,std::uint64_t lost) {
            droppedFrames_+=lost;lastLossNs_=monotonicNs();error_=reason;active_=false;finishing_=true;wake_.notify_all();return false;
        };
        constexpr auto full="磁盘写入过慢：录音缓冲已满，录音已停止";
        if (options_.onSquelch && !open) {
            if (gateOpen_.exchange(false)) {
                if (packets_==packetLimit) return reject(full,0);
                queue_[(head_+packets_++)%packetLimit]={};
                wake_.notify_one();
            }
            return true;
        }
        if (!count) return false;
        if (!inputChannels) inputChannels=channels_;
        if (!samples || count%inputChannels || inputChannels<channels_)
            return reject("录音数据不是完整的采样帧，录音已停止",0);
        const auto frames=count/inputChannels;
        if (packets_==packetLimit || count>(capacity-queuedBytes_)/sizeof(float)) return reject(full,frames);
        const auto bytes=count*sizeof(float);
        auto& packet=queue_[(head_+packets_++)%packetLimit];
        packet={tail_,bytes,inputChannels,options_.onSquelch && !gateOpen_.exchange(true) ? Clock::now() : Clock::time_point{},rf};
        const auto first=std::min(bytes,capacity-tail_);
        std::memcpy(pool_.get()+tail_,samples,first);
        if (bytes>first) std::memcpy(pool_.get(),static_cast<const char*>(samples)+first,bytes-first);
        tail_=(tail_+bytes)%capacity;
        queuedBytes_+=bytes;
        peakBytes_=std::max(peakBytes_,queuedBytes_);
        // A discontinuity before the first recorded frame is outside this recording.
        if (acceptedFrames_ && rf && rf->gap.unknown) ++unknownGaps_;
        acceptedFrames_+=frames;
        wake_.notify_one();return true;
    }
    // Output never exceeds the input stride, so in-place conversion is safe.
    void convert(std::vector<char>& block,unsigned inputChannels) const {
        if (block.empty() || (options_.encoding==WavEncoding::Float32 && inputChannels==channels_)) return;
        const auto frames=block.size()/(sizeof(float)*inputChannels);
        if (iqRecording_) {
            packIq(block.data(),frames*inputChannels,block.data());
        } else {
            auto sample=[&](std::size_t i) {float v;std::memcpy(&v,block.data()+sizeof(float)*i,sizeof(v));return v;};
            char* output = block.data();
            for (std::size_t frame = 0; frame < frames; ++frame) {
                for (unsigned c = 0; c < channels_; ++c) {
                    auto value = sample(frame * inputChannels + c);
                    if (channels_ == 1 && inputChannels == 2) value = 0.5f * (value + sample(frame * 2 + 1));
                    value = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
                    switch (options_.encoding) {
                    case WavEncoding::Float32:
                        std::memcpy(output, &value, sizeof(value)); output += sizeof(value); break;
                    case WavEncoding::Pcm16: {
                        const auto bits = static_cast<std::uint16_t>(std::lround(value * (value < 0 ? 32768.0f : 32767.0f)));
                        *output++ = static_cast<char>(bits & 255u); *output++ = static_cast<char>(bits >> 8); break;
                    }
                    case WavEncoding::Pcm8:
                        *output++ = static_cast<char>(128 + std::lround(value * (value < 0 ? 128.0f : 127.0f))); break;
                    }
                }
            }
        }
        block.resize(frames*frameBytes_);
    }
    void fail(const char* error) {
        std::lock_guard lock(mutex_);
        if (error_.empty()) error_ = error;
        active_.store(false, std::memory_order_release); finishing_ = true;
        // Includes unprocessed history and the current partially written block.
        if (!lossAccounted_) {
            droppedFrames_+=acceptedFrames_-std::min(acceptedFrames_,bytesWritten()/frameBytes_);
            if (droppedFrames_) lastLossNs_=monotonicNs();
            lossAccounted_=true;
        }
        packets_=queuedBytes_=0;
    }
    std::filesystem::path segmentPath() const {
        std::ostringstream suffix;
        if (options_.onSquelch) suffix << '.' << burstStamp_ << ".burst" << std::setfill('0') << std::setw(3) << burstIndex_;
        if (segmentIndex_ > 1) suffix << ".part" << std::setfill('0') << std::setw(3) << segmentIndex_;
        auto name = rootPath_.stem(); name += suffix.str(); name += rootPath_.extension();
        return rootPath_.parent_path() / name;
    }
    bool writeHeader() {
        if (sigmf_) { dataOffset_ = 0; return true; }
        std::ostringstream header(std::ios::binary);
        dataOffset_ = wav_detail::writeHeader(header, rate_, channels_, centerFrequency_, dataBytes_,
                                              iqRecording_, options_.iqProcessing, options_.encoding,
                                              options_.recordRfBlocks ? &segmentRf_ : nullptr, segmentStartFrame_, segmentBlockOffset_,trailerBytes_);
        const auto bytes = header.str();
        return header.good() && file_.write(bytes.data(), bytes.size()) == bytes.size();
    }
    bool openSegment() {
        currentPath_ = segmentPath();
        trailerBytes_=0; timeline_.clear();
        dataBytes_ = 0;
        auto metadataPath = currentPath_;
        if (sigmf_) metadataPath.replace_extension(".sigmf-meta");
        else metadataPath += ".json";
        if (options_.writeMetadata) {
            std::error_code error;
            if (std::filesystem::exists(metadataPath, error) || error) {
                fail("无法创建录音元数据：同名 JSON 已存在或目录不可访问"); return false;
            }
        }
        if (!file_.open(currentPath_)) {
            fail("无法创建录音文件：文件已存在或目录不可写"); return false;
        }
        if (!writeHeader()) {
            fail("写入 WAV 文件头失败"); file_.close(); return false;
        }
        if (options_.writeMetadata) {
            if (!metadataFile_.open(metadataPath)) {
                fail("无法创建录音元数据：同名 JSON 已存在或目录不可写"); file_.close(); return false;
            }
            if (!writeMetadata(false, false)) {
                fail("写入录音元数据失败"); metadataFile_.close(); file_.close(); return false;
            }
        }
        return true;
    }
    bool writeMetadata(bool complete, bool finalSession) {
        if (!options_.writeMetadata) return true;
        if (sigmf_) {
            // Each rotated segment is a standalone pair. Sample indices start at zero in that dataset.
            std::ostringstream json;
            json.imbue(std::locale::classic());
            const char* datatype = options_.encoding == WavEncoding::Pcm8 ? "cu8"
                : options_.encoding == WavEncoding::Pcm16 ? "ci16_le" : "cf32_le";
            json << std::setprecision(17) << "{\n  \"global\":{\"core:version\":\"1.2.0\",\"core:datatype\":\"" << datatype << "\","
                 << "\"core:sample_rate\":" << inputRate_ << ",\"core:recorder\":\"SDRX\"";
            if(segmentRf_.deviceTimeNs || !timeline_.empty()) json << ",\"core:extensions\":[{\"name\":\"sdrx\",\"version\":\"1.0.0\",\"optional\":true}]";
            json << "},\n  \"captures\":[{\"core:sample_start\":0,\"core:frequency\":" << centerFrequency_;
            if (auto first=advanceRf(segmentRf_,segmentBlockOffset_,inputRate_);first.captureUtcNs)
                json << ",\"core:datetime\":\"" << captureIsoUtc(*first.captureUtcNs) << "\"";
            if(segmentRf_.deviceTimeNs) json << ",\"sdrx:device_time_ns\":\"" << *segmentRf_.deviceTimeNs << "\",\"sdrx:block_sample_offset\":" << segmentBlockOffset_;
            json << "}],\n  \"annotations\":" << encodeTimeline(timeline_) << "\n}\n";
            const auto data = json.str();
            return metadataFile_.rewind() && metadataFile_.write(data.data(), data.size()) == data.size()
                && metadataFile_.truncate(data.size());
        }
        std::vector<Annotation> events;
        std::map<std::string, std::string> inheritedControls;
        std::uint64_t omitted = 0, dropped = 0;
        std::uint64_t controlOmitted = 0;
        std::string error;
        const auto endFrame = segmentStartFrame_ + dataBytes_ / frameBytes_;
        {
            std::lock_guard lock(mutex_);
            omitted = annotationsOmitted_; dropped = droppedFrames_; error = error_;
            inheritedControls = lastControls_;
            controlOmitted = controlUpdatesOmitted_;
            for (auto it = annotations_.begin(); it != annotations_.end();) {
                if (it->frame < endFrame || (finalSession && it->frame == endFrame)) {
                    if (it->frame >= segmentStartFrame_) events.push_back(*it);
                    if (lastControls_.size() < 256 || lastControls_.contains(it->event))
                        lastControls_[it->event] = it->value;
                    else ++controlUpdatesOmitted_;
                    it = annotations_.erase(it);
                } else ++it;
            }
        }
        const auto number = [](double value) {
            if (!std::isfinite(value)) return std::string("null");
            std::ostringstream text; text.imbue(std::locale::classic()); text << std::setprecision(17) << value;
            return text.str();
        };
        const char* dataType = "float32_le";
        if (options_.encoding == WavEncoding::Pcm8) dataType = "uint8";
        if (options_.encoding == WavEncoding::Pcm16) dataType = "int16_le";
        std::ostringstream json;
        json.imbue(std::locale::classic());
        json << "{\n  \"sdrx_recording_version\": 1,\n"
             << "  \"container\": \"WAV/RF64\",\n  \"datatype\": \"" << dataType << "\",\n"
             << "  \"signal_type\": " << wav_detail::jsonString(iqRecording_ ? "iq" : "audio") << ",\n"
             << "  \"recording_file\": " << wav_detail::jsonString(wav_detail::pathUtf8(rootPath_.filename())) << ",\n"
             << "  \"segment_file\": " << wav_detail::jsonString(wav_detail::pathUtf8(currentPath_.filename())) << ",\n"
             << "  \"segment_index\": " << segmentIndex_ << ",\n"
             << "  \"recording_started_utc\": " << wav_detail::jsonString(startedUtc_) << ",\n"
             << "  \"sample_rate\": " << rate_ << ",\n  \"channels\": " << channels_ << ",\n"
             << "  \"sample_rate_exact\": " << number(inputRate_) << ",\n"
             << "  \"bits_per_sample\": " << static_cast<unsigned>(options_.encoding) << ",\n"
             << "  \"sample_start\": " << segmentStartFrame_ << ",\n"
             << "  \"sample_count\": " << dataBytes_ / frameBytes_ << ",\n"
             << "  \"initial_parameters_scope\": \"session-start\",\n"
             << "  \"rf_parameters_scope\": \"segment-start\",\n"
             << "  \"center_frequency_hz\": " << number(centerFrequency_) << ",\n"
             << "  \"frequency_correction_ppm\": " << number(segmentRf_.ppm) << ",\n"
             << "  \"rf_block_time_ns\": " << (segmentRf_.deviceTimeNs ? std::to_string(*segmentRf_.deviceTimeNs) : "null") << ",\n"
             << "  \"rf_block_sample_offset\": " << segmentBlockOffset_ << ",\n"
             << "  \"tuned_frequency_hz\": " << number(options_.tunedFrequencyHz) << ",\n"
             << "  \"audio_route\": " << wav_detail::jsonString(options_.audioRoute) << ",\n"
             << "  \"secondary_frequency_hz\": " << number(options_.secondaryFrequencyHz) << ",\n"
             << "  \"secondary_mode\": " << wav_detail::jsonString(options_.secondaryDemodulation) << ",\n"
             << "  \"demodulation\": " << wav_detail::jsonString(options_.demodulation) << ",\n"
             << "  \"source_name\": " << wav_detail::jsonString(options_.sourceName) << ",\n";
        if (iqRecording_) {
            json << "  \"remove_dc\": " << (options_.iqProcessing.removeDc ? "true" : "false") << ",\n"
                 << "  \"iq_correction\": " << (options_.iqProcessing.correction ? "true" : "false") << ",\n"
                 << "  \"invert_spectrum\": " << (options_.iqProcessing.invertSpectrum ? "true" : "false") << ",\n";
        }
        json << "  \"complete\": " << (complete && error.empty() ? "true" : "false") << ",\n"
             << "  \"last_segment\": " << (finalSession ? "true" : "false") << ",\n"
             << "  \"recording_frames_dropped\": " << dropped << ",\n"
             << "  \"drop_count_scope\": \"writer-rejected-or-unwritten-frames\",\n"
             << "  \"error\": " << wav_detail::jsonString(error) << ",\n"
             << "  \"rf_events\": " << encodeTimeline(timeline_) << ",\n"
             << "  \"annotation_clock\": \"input-frame-at-control-request\",\n"
             << "  \"control_state_updates_omitted\": " << controlOmitted << ",\n"
             << "  \"last_controls_before_segment\": {";
        std::size_t controlIndex = 0;
        for (const auto& [event, value] : inheritedControls) {
            if (controlIndex++) json << ',';
            json << "\n    " << wav_detail::jsonString(event) << ": " << wav_detail::jsonString(value);
        }
        json << "\n  },\n  \"annotations_omitted\": " << omitted << ",\n  \"annotations\": [";
        for (std::size_t i = 0; i < events.size(); ++i) {
            if (i) json << ',';
            json << "\n    {\"sample_start\": " << events[i].frame
                 << ", \"event\": " << wav_detail::jsonString(events[i].event)
                 << ", \"value\": " << wav_detail::jsonString(events[i].value) << '}';
        }
        json << "\n  ]\n}\n";
        const auto text = json.str();
        return metadataFile_.rewind() && metadataFile_.write(text.data(), text.size()) == text.size()
            && metadataFile_.truncate(text.size());
    }
    bool finishSegment(bool finalSession) {
        if (!file_.isOpen()) return false;
        // Preserve only the successfully written complete frames after a disk error.
        if (iqRecording_ && finalSession) {
            std::lock_guard lock(mutex_);
            if (droppedFrames_) {
                const auto end=dataBytes_/frameBytes_;
                if (timeline_.empty() || timeline_.back().offset!=end) {
                    auto rf=rfAt(timeline_,end,inputRate_).value_or(segmentRf_);
                    rf.gap={};
                    timeline_.push_back({end,segmentStartFrame_+end,rf});
                }
                // A rejected tail is a writer loss at EOF, never an input gap.
                timeline_.back().writerDropped=droppedFrames_;
            }
        }
        const auto end=dataOffset_+dataBytes_+(dataBytes_&1);
        bool trailerOk=true;
        if (!sigmf_ && !timeline_.empty()) {
            const auto chunk=wav_detail::timelineChunk(timeline_);
            trailerOk=file_.seek(end) && file_.write(chunk.data(),chunk.size())==chunk.size();
            if (trailerOk) trailerBytes_=chunk.size();
        }
        const bool headerOk=file_.rewind() && writeHeader() && file_.truncate(end+trailerBytes_) && trailerOk;
        if (!headerOk) fail("录音文件结束信息写入失败");
        const bool closeOk = file_.close();
        if (!closeOk) fail("关闭录音文件失败");
        bool metadataOk = true;
        if (metadataFile_.isOpen()) {
            metadataOk = writeMetadata(headerOk && closeOk, finalSession);
            if (!metadataOk) fail("录音元数据结束信息写入失败");
            if (!metadataFile_.close()) { metadataOk = false; fail("关闭录音元数据失败"); }
        }
        // Only publish completed IQ segments. The application correlates the
        // interval with location events without touching the sample queue.
        if(iqRecording_ && headerOk && closeOk && dataBytes_ && !timeline_.empty()) {
            auto first=timeline_.front().rf.captureUtcNs;
            auto last=rfAt(timeline_,dataBytes_/frameBytes_,inputRate_);
            if(first && last && last->captureUtcNs && *last->captureUtcNs>*first) {
                std::lock_guard lock(mutex_);
                if(windows_.size()>=512) windows_.pop_front();
                windows_.push_back({currentPath_,*first/1000000,*last->captureUtcNs/1000000});
            }
        }
        return headerOk && closeOk && metadataOk;
    }
    // Subtract integer epochs before converting, keeping nanosecond resolution
    // even for absolute timestamps near the int64 limits.
    bool clockBreak(const RfBlockState& previous, const RfBlockState& next, std::size_t frames) const {
        // A reader of standard SigMF may ignore SDRX annotations. Open a
        // new dataset with its own core:datetime after an untimed outage.
        if (sigmf_ && next.gap.has(Gap::Clock) && next.gap.unknown && next.captureUtcNs) return true;
        if (previous.deviceTimeNs.has_value() != next.deviceTimeNs.has_value()) return true;
        if (!next.deviceTimeNs) return false;
        const auto a = *previous.deviceTimeNs, b = *next.deviceTimeNs;
        const double delta = b >= a ? double(std::uint64_t(b) - std::uint64_t(a)) : -double(std::uint64_t(a) - std::uint64_t(b));
        return std::abs(delta - frames * 1.e9 / inputRate_) > std::max(2., 0.5e9 / inputRate_);
    }
    void writeLoop(std::deque<HistoryBlock> history) {
        std::optional<RfBlockState> previousRf;
        std::size_t previousFrames = 0;
        bool failed = false;
        std::vector<char> live;
        const auto started=std::chrono::steady_clock::now();
        bool catchingUp=!history.empty();
        for (;;) {
            Packet packet{};
            std::vector<char> prefix;
            const bool historical=!history.empty();
            if (historical) {
                auto& saved=history.front();
                packet.rf=saved.rf;
                packet.channels=2;
                prefix=std::move(saved.bytes);
                history.pop_front();
            } else {
                std::unique_lock lock(mutex_);
                if (catchingUp && !packets_) {
                    catchupMs_=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
                    catchingUp=false;
                }
                wake_.wait(lock,[this]{return finishing_ || packets_;});
                if (!packets_) break;
                packet=queue_[head_];
                head_=(head_+1)%packetLimit;--packets_;
                // The bytes remain reserved while copying, but the queue
                // mutex is free for incoming samples.
                lock.unlock();
                live.resize(packet.bytes);
                if (packet.bytes) {
                    const auto first=std::min(packet.bytes,capacity-packet.offset);
                    std::memcpy(live.data(),pool_.get()+packet.offset,first);
                    if (first<packet.bytes) std::memcpy(live.data()+first,pool_.get(),packet.bytes-first);
                }
                lock.lock();queuedBytes_-=packet.bytes;
            }
            auto& block=historical ? prefix : live;
            convert(block,packet.channels);
            if (block.empty()) {
                if (file_.isOpen() && !finishSegment(true)) break;
                segmentStartFrame_ += dataBytes_ / frameBytes_;
                continue;
            }
            if (packet.opened != Clock::time_point{}) {
                const auto seconds = Clock::to_time_t(packet.opened);
                std::tm utc{};
#ifdef _WIN32
                gmtime_s(&utc, &seconds);
#else
                gmtime_r(&seconds, &utc);
#endif
                std::ostringstream stamp;
                stamp << std::put_time(&utc, "%Y%m%dT%H%M%SZ");
                burstStamp_ = stamp.str();
                ++burstIndex_;
                segmentIndex_ = 1;
                if (!openSegment()) { fail("创建静噪录音段失败"); break; }
            }
            const bool clockChanged = packet.rf && previousRf && clockBreak(*previousRf, *packet.rf, previousFrames);
            bool changed=false;
            if (packet.rf && previousRf) {
                auto& rf=*packet.rf;
                const auto& before=*previousRf;
                changed=rf.revision!=before.revision || rf.gainDb!=before.gainDb || rf.automaticGain!=before.automaticGain ||
                    rf.processing.correction!=before.processing.correction || rf.processing.removeDc!=before.processing.removeDc ||
                    rf.processing.invertSpectrum!=before.processing.invertSpectrum || rf.ppm!=before.ppm;
                if (rf.centerHz!=before.centerHz && !rf.gap.has(Gap::Retune)) rf.gap.add(Gap::Retune,0);
                if (changed && !rf.gap) rf.gap.add(Gap::Reconfigure,0);
                if (clockChanged && !rf.gap) rf.gap.add(Gap::Clock);
            }
            previousRf = packet.rf;
            previousFrames = block.size() / frameBytes_;
            std::size_t position = 0;
            while (position < block.size()) {
                const bool rfChanged = packet.rf && (segmentRf_.centerHz != packet.rf->centerHz || segmentRf_.ppm != packet.rf->ppm);
                if (dataBytes_ && (rfChanged || (clockChanged && position == 0) || timeline_.size()>=maxRecordingEvents ||
                                   (segmentBytes_ && dataBytes_ >= segmentBytes_))) {
                    if (!finishSegment(false)) { failed = true; break; }
                    segmentStartFrame_ += dataBytes_ / frameBytes_;
                    ++segmentIndex_;
                    if (packet.rf) { segmentRf_ = *packet.rf; centerFrequency_ = segmentRf_.centerHz; segmentBlockOffset_ = position / frameBytes_; }
                    if (!openSegment()) { failed = true; break; }
                }
                if (!dataBytes_ && packet.rf) {
                    segmentRf_ = *packet.rf; centerFrequency_ = segmentRf_.centerHz; segmentBlockOffset_ = position / frameBytes_;
                }
                if (packet.rf && (!dataBytes_ || (position==0 && (changed || packet.rf->gap)))) {
                    const auto offset=dataBytes_/frameBytes_;
                    auto state=advanceRf(*packet.rf,position/frameBytes_,inputRate_);
                    if (!state.sourceIndex) state.processing=options_.iqProcessing;
                    timeline_.push_back({offset,segmentStartFrame_+offset,state});
                }
                const auto remaining = block.size() - position;
                const auto amount = static_cast<std::size_t>(segmentBytes_
                    ? std::min<std::uint64_t>(remaining, segmentBytes_ - dataBytes_) : remaining);
                if (amount > std::uint64_t(std::numeric_limits<std::streamoff>::max()) - dataOffset_ - dataBytes_) {
                    fail("录音超出文件系统可寻址长度，已停止并保存"); failed = true; break;
                }
                const auto allowed=payloadLimit_ ? std::min(amount,payloadLimit_(amount)) : amount;
                const auto written=file_.write(block.data()+position,allowed);
                const auto alignedWritten = written / frameBytes_ * frameBytes_;
                dataBytes_ += alignedWritten;
                bytesWritten_.fetch_add(alignedWritten, std::memory_order_relaxed);
                position += alignedWritten;
                if (written != amount) { fail("录音写入失败：磁盘已满或设备不可用"); failed = true; break; }
            }
            if (failed) { fail("录音已停止"); break; }
        }
        if (file_.isOpen()) (void)finishSegment(true);
        active_.store(false, std::memory_order_release);
    }

    mutable std::mutex mutex_;
    std::deque<SegmentWindow> windows_;
    std::condition_variable wake_;
    std::thread worker_;
    wav_detail::ExclusiveFile file_;
    wav_detail::ExclusiveFile metadataFile_;
    PayloadLimit payloadLimit_;
    std::unique_ptr<char[]> pool_;
    std::unique_ptr<Packet[]> queue_;
    std::size_t head_=0,tail_=0,packets_=0,peakBytes_=0;
    double catchupMs_=0;
    std::int64_t lastLossNs_=0;
    bool lossAccounted_=false;
    std::atomic<bool> gateOpen_{false};
    unsigned burstIndex_ = 0;
    std::string burstStamp_;
    std::vector<Annotation> annotations_;
    std::map<std::string, std::string> lastControls_;
    std::size_t queuedBytes_ = 0;
    bool finishing_ = true;
    std::atomic<bool> active_{false};
    std::string error_;
    double inputRate_ = 48000;
    std::uint32_t rate_ = 48000;
    unsigned channels_ = 1;
    std::uint64_t frameBytes_ = sizeof(float);
    double centerFrequency_ = std::numeric_limits<double>::quiet_NaN();
    RecordingTimeline timeline_;
    std::uint64_t trailerBytes_=0;
    RfBlockState segmentRf_{};
    std::uint64_t segmentBlockOffset_ = 0;
    bool iqRecording_ = false, sigmf_ = false;
    RecordingOptions options_;
    std::filesystem::path rootPath_, currentPath_;
    std::uint64_t segmentIndex_ = 1, segmentBytes_ = 0, segmentStartFrame_ = 0;
    std::uint64_t acceptedFrames_ = 0, droppedFrames_ = 0, annotationsOmitted_ = 0, unknownGaps_=0;
    std::uint64_t controlUpdatesOmitted_ = 0;
    std::string startedUtc_;
    std::uint64_t dataBytes_ = 0;
    std::uint64_t dataOffset_ = 0;
    std::atomic<std::uint64_t> bytesWritten_{0};
};

} // namespace sdrx
