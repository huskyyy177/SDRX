#include "core/SampleSource.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace sdrx {
namespace {
std::uint32_t readU32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8)
           | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
std::uint16_t readU16(const std::uint8_t* p) {
    return std::uint16_t(p[0]) | (std::uint16_t(p[1]) << 8);
}
std::uint64_t readU64(const std::uint8_t* p) {
    return std::uint64_t(readU32(p)) | (std::uint64_t(readU32(p + 4)) << 32);
}
bool chunkIdEquals(const std::uint8_t* p, const char* id) { return std::memcmp(p, id, 4) == 0; }
bool validCenter(double hz) { return std::isfinite(hz) && hz >= 0.0 && hz <= 100.0e9; }
cf32 oscillator(double phase, float amplitude = 1.0f) {
    return cf32(amplitude * static_cast<float>(std::cos(phase)),
                amplitude * static_cast<float>(std::sin(phase)));
}
double speech(double t) {
    const double envelope = 0.45 + 0.30 * std::sin(kTwoPi * 2.3 * t) + 0.20 * std::sin(kTwoPi * 3.7 * t);
    return envelope * (0.45 * std::sin(kTwoPi * 180.0 * t)
        + 0.25 * std::sin(kTwoPi * 430.0 * t) + 0.18 * std::sin(kTwoPi * 900.0 * t)
        + 0.12 * std::sin(kTwoPi * 1500.0 * t));
}
double morseEnvelope(double t) {
    // Repeated "SOS": dot=80 ms; rounded 4 ms edges avoid key-click splatter.
    constexpr char pattern[] = "1010100011101110111000101010000000";
    const double unit = t / 0.080;
    const auto slot = static_cast<std::size_t>(unit) % (sizeof(pattern) - 1);
    if (pattern[slot] != '1') return 0.0;
    const double fraction = unit - std::floor(unit);
    return std::min({1.0, fraction / 0.05, (1.0 - fraction) / 0.05});
}
cf32 sideband(double t, double carrier, double sign) {
    const double env = 0.55 + 0.35 * std::sin(kTwoPi * 2.3 * t);
    return oscillator(kTwoPi * (carrier + sign * 220.0) * t, static_cast<float>(0.18 * env))
         + oscillator(kTwoPi * (carrier + sign * 660.0) * t, static_cast<float>(0.10 * env))
         + oscillator(kTwoPi * (carrier + sign * 1320.0) * t, static_cast<float>(0.06 * env));
}
} // namespace

void SourcePacer::reset() {
    std::lock_guard lock(mutex_);
    emitted_ = 0; started_ = false; cancelled_.store(false, std::memory_order_release);
}
void SourcePacer::cancel() {
    // The mutex prevents losing a notification between wait's predicate and sleep.
    { std::lock_guard lock(mutex_); cancelled_.store(true, std::memory_order_release); }
    wake_.notify_all();
}
bool SourcePacer::wait(std::size_t count, double sampleRate, bool enabled) {
    if (cancelled()) return false;
    if (!enabled) return true;
    std::unique_lock lock(mutex_);
    if (!started_) { began_ = std::chrono::steady_clock::now(); started_ = true; }
    emitted_ += count;
    const auto target = began_ + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(static_cast<double>(emitted_) / sampleRate));
    wake_.wait_until(lock, target, [this] { return cancelled(); });
    return !cancelled();
}

DemoSource::DemoSource(DemoMode mode, double sampleRate, bool paced)
    : mode_(mode), paced_(paced), sampleRate_(sampleRate) {
    if (!std::isfinite(sampleRate) || sampleRate < 1000.0 || sampleRate > 100.0e6)
        throw std::invalid_argument("Demo sample rate must be between 1 kSa/s and 100 MSa/s");
    if (mode == DemoMode::WfmTone && sampleRate < 240000.0)
        throw std::invalid_argument("WFM demo requires at least 240 kSa/s");
    info_.sampleRate = sampleRate;
    info_.type = "demo";
    info_.centerFrequency = kDemoReferenceHz;
    const char* names[] = {"NFM 语音样多音", "AM 语音样多音", "WFM 广播多音",
                          "USB 单边带", "LSB 单边带", "CW · SOS", "混合频段"};
    info_.name = std::string("内置演示 · ") + names[static_cast<unsigned>(mode)];
}
float DemoSource::nextUniform() {
    rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
    return static_cast<float>(rng_ & 0x00ffffffu) / 8388608.0f - 1.0f;
}
bool DemoSource::start(std::string* error) { (void)error; pacer_.reset(); return true; }
bool DemoSource::setCenterFrequency(double hz) {
    if (!validCenter(hz)) return false;
    info_.centerFrequency = hz; return true;
}
void DemoSource::rewind() {
    carrierPhase_ = loPhase_ = 0.0; generated_ = 0; rng_ = 0x9e3779b9u; pacer_.reset();
}
std::ptrdiff_t DemoSource::read(cf32* dst, std::size_t maxSamples) {
    if (pacer_.cancelled()) return 0;
    // Transmitters live at fixed RF frequencies. Select them before mixing to
    // baseband, otherwise out-of-window stations fold back at multiples of Fs.
    const double shift = kDemoReferenceHz - info_.centerFrequency;
    const auto inWindow = [&](double offset, double low = 0.0, double high = 0.0) {
        const double baseband = shift + offset;
        return baseband + low >= -sampleRate_ * 0.5 && baseband + high < sampleRate_ * 0.5;
    };
    const bool multi = mode_ == DemoMode::MultiSignal;
    const bool wfm = mode_ == DemoMode::WfmTone;
    const bool fmTransmitter = wfm || multi || mode_ == DemoMode::NfmTone;
    const bool fmInBand = (wfm && inWindow(0, -90000, 90000))
        || ((multi || mode_ == DemoMode::NfmTone) && inWindow(kDemoVoiceOffsetHz, -4500, 4500));
    const double amOffset = multi ? -50000.0 : kDemoVoiceOffsetHz;
    const bool am = (multi || mode_ == DemoMode::AmTone) && inWindow(amOffset, -1600, 1600);
    const double ssbOffset = multi ? 65000.0 : kDemoVoiceOffsetHz;
    const bool lsb = mode_ == DemoMode::LsbTone;
    const bool ssb = (multi || lsb || mode_ == DemoMode::UsbTone)
        && inWindow(ssbOffset, lsb ? -1330 : 210, lsb ? -210 : 1330);
    const double cwOffset = multi ? -90000.0 : kDemoVoiceOffsetHz;
    const bool cw = (multi || mode_ == DemoMode::CwTone) && inWindow(cwOffset, -250, 250);
    const double ref1 = wfm ? -180000.0 : -70000.0, ref2 = wfm ? 190000.0 : 95000.0;
    const bool hearRef1 = inWindow(ref1), hearRef2 = inWindow(ref2);
    // Keep the receiver LO phase continuous across blocks and retunes. The RF
    // displacement can be many sample rates, so reduce it before integration.
    const double loStep = kTwoPi * std::remainder(shift, sampleRate_) / sampleRate_;
    auto lo = std::polar(1.0, loPhase_);
    const auto increment = std::polar(1.0, loStep);
    for (std::size_t i = 0; i < maxSamples; ++i) {
        if ((i & 1023u) == 0 && pacer_.cancelled()) { loPhase_ = std::arg(lo); return 0; }
        const double t = static_cast<double>(generated_) / sampleRate_;
        const double message = (am || (fmTransmitter && !wfm)) ? speech(t) : 0.0;
        cf32 sample{};
        if (fmTransmitter) {
            double frequency = kDemoVoiceOffsetHz + 2500.0 * message;
            if (wfm) {
                const double pilotPhase = kTwoPi * 19000.0 * t;
                const double left = 0.50 * std::sin(kTwoPi * 700.0 * t);
                const double right = 0.45 * std::sin(kTwoPi * 1300.0 * t);
                const double stereoMultiplex = 0.5 * (left + right)
                    + 0.5 * (left - right) * std::sin(2.0 * pilotPhase) + 0.1 * std::sin(pilotPhase);
                frequency = 75000.0 * stereoMultiplex;
            }
            carrierPhase_ = std::remainder(carrierPhase_ + kTwoPi * frequency / sampleRate_, kTwoPi);
            if (fmInBand) sample = oscillator(carrierPhase_, 0.35f);
        }
        if (am) sample += oscillator(kTwoPi * amOffset * t, multi ? static_cast<float>(0.12 * (1.0 + 0.6 * message))
                                                                  : static_cast<float>(0.35 * (1.0 + 0.65 * message)));
        if (ssb) sample += sideband(t, ssbOffset, lsb ? -1.0 : 1.0) * (multi ? 0.4f : 1.0f);
        if (cw) sample += oscillator(kTwoPi * cwOffset * t, static_cast<float>((multi ? 0.07 : 0.35) * morseEnvelope(t)));
        if (hearRef1) sample += oscillator(kTwoPi * ref1 * t, 0.025f);
        if (hearRef2) sample += oscillator(kTwoPi * ref2 * t, 0.012f);
        const float noiseI = nextUniform() * 0.0015f, noiseQ = nextUniform() * 0.0015f;
        dst[i] = sample * static_cast<cf32>(lo) + cf32(noiseI, noiseQ);
        lo *= increment;
        ++generated_;
    }
    loPhase_ = std::arg(lo);
    return pacer_.wait(maxSamples, sampleRate_, paced_) ? static_cast<std::ptrdiff_t>(maxSamples) : 0;
}

WavIqSource::WavIqSource(std::filesystem::path path, bool loop, bool paced, unsigned pair)
    : path_(std::move(path)), loop_(loop), paced_(paced), pair_(pair) {
    info_.type = "wav";
    const auto filename = path_.filename().u8string();
    info_.name = "WAV 回放 · " + std::string(reinterpret_cast<const char*>(filename.data()), filename.size());
    open_ = parseHeader();
}
bool WavIqSource::parseHeader() {
    file_.open(path_, std::ios::binary);
    if (!file_) { error_ = "无法打开 WAV 文件"; return false; }
    file_.seekg(0, std::ios::end);
    const auto end = file_.tellg();
    if (end < 12) { error_ = "WAV 文件头不完整"; return false; }
    const auto fileSize = static_cast<std::uint64_t>(end);
    file_.seekg(0);
    std::uint8_t header[12]{};
    file_.read(reinterpret_cast<char*>(header), 12);
    const bool rf64 = chunkIdEquals(header, "RF64");
    if (!file_ || (!rf64 && !chunkIdEquals(header, "RIFF")) || !chunkIdEquals(header + 8, "WAVE")) {
        error_ = "不是有效的 RIFF/RF64 WAVE 文件"; return false;
    }
    std::uint64_t riffSize = readU32(header + 4), firstChunk = 12, rf64DataSize = 0;
    struct ExtendedSize { std::array<std::uint8_t, 4> id; std::uint64_t size; bool used = false; };
    std::vector<ExtendedSize> extendedSizes;
    if (rf64) {
        std::uint8_t ds64[36]{};
        file_.read(reinterpret_cast<char*>(ds64), sizeof(ds64));
        if (!file_ || !chunkIdEquals(ds64, "ds64") || readU32(ds64 + 4) < 28) {
            error_ = "RF64 缺少完整的首个 ds64 块"; return false;
        }
        const std::uint64_t ds64Size = readU32(ds64 + 4);
        const std::uint64_t entries = readU32(ds64 + 32);
        if (ds64Size > fileSize - 20 || entries > (ds64Size - 28) / 12 || entries > 65536) {
            error_ = "RF64 ds64 长度表无效或超出文件范围"; return false;
        }
        if (riffSize == 0xffffffffu) riffSize = readU64(ds64 + 8);
        rf64DataSize = readU64(ds64 + 16);
        if (riffSize < 40 || riffSize > fileSize - 8) {
            error_ = "RF64 RIFF 长度无效或超出文件范围"; return false;
        }
        if (ds64Size > riffSize - 12) { error_ = "RF64 ds64 块超出 RIFF 范围"; return false; }
        extendedSizes.reserve(static_cast<std::size_t>(entries));
        for (std::uint64_t i = 0; i < entries; ++i) {
            std::uint8_t entry[12]{};
            file_.read(reinterpret_cast<char*>(entry), sizeof(entry));
            if (!file_) { error_ = "RF64 ds64 长度表不完整"; return false; }
            extendedSizes.push_back({{entry[0], entry[1], entry[2], entry[3]}, readU64(entry + 4)});
        }
        firstChunk = 20 + ds64Size + (ds64Size & 1u);
    }
    if (riffSize != 0 && (riffSize < 4 || riffSize > fileSize - 8)) {
        error_ = "WAV RIFF 长度超出文件范围"; return false;
    }
    const std::uint64_t riffEnd = riffSize == 0 ? fileSize : riffSize + 8;
    bool haveFormat = false, haveData = false;
    std::string timelineJson;
    unsigned declaredAlign = 0;
    for (std::uint64_t position = firstChunk; position <= riffEnd && riffEnd - position >= 8;) {
        file_.clear(); file_.seekg(static_cast<std::streamoff>(position));
        std::uint8_t chunk[8]{};
        file_.read(reinterpret_cast<char*>(chunk), 8);
        if (!file_) { error_ = "WAV 块头不完整"; return false; }
        std::uint64_t size = readU32(chunk + 4);
        const auto payload = position + 8;
        if (rf64 && size == 0xffffffffu) {
            if (chunkIdEquals(chunk, "data") && !haveData) size = rf64DataSize;
            else {
                const auto entry = std::find_if(extendedSizes.begin(), extendedSizes.end(), [&](const ExtendedSize& value) {
                    return !value.used && std::memcmp(value.id.data(), chunk, 4) == 0;
                });
                if (entry == extendedSizes.end()) { error_ = "RF64 块缺少 ds64 长度记录"; return false; }
                size = entry->size; entry->used = true;
            }
        }
        if (size > riffEnd - payload) { error_ = "WAV 块超出文件范围，录音可能未完成"; return false; }
        if ((size & 1u) && size == riffEnd - payload) { error_ = "WAV 块缺少对齐字节"; return false; }
        if (chunkIdEquals(chunk, "fmt ")) {
            if (size < 16) { error_ = "WAV fmt 块太小"; return false; }
            std::uint8_t fmt[40]{};
            const auto toRead = static_cast<std::streamsize>(std::min<std::uint64_t>(size, sizeof(fmt)));
            file_.read(reinterpret_cast<char*>(fmt), toRead);
            if (file_.gcount() != toRead) { error_ = "WAV fmt 块不完整"; return false; }
            format_ = readU16(fmt); channels_ = readU16(fmt + 2);
            sampleRate_ = readU32(fmt + 4); declaredAlign = readU16(fmt + 12);
            bitsPerSample_ = readU16(fmt + 14);
            if (format_ == 0xfffe) {
                const std::uint8_t guidTail[12] = {0,0,16,0,128,0,0,170,0,56,155,113};
                if (size < 40 || readU16(fmt + 16) < 22 || std::memcmp(fmt + 28, guidTail, 12) != 0) {
                    error_ = "WAV extensible 格式无效"; return false;
                }
                format_ = readU32(fmt + 24);
            }
            haveFormat = true;
        } else if (chunkIdEquals(chunk, "data") && !haveData) {
            dataOffset_ = payload; dataBytes_ = size; haveData = true;
        } else if (chunkIdEquals(chunk, "sdrt")) {
            std::uint8_t media[8]{};
            if (size != sizeof(media)) { error_ = "WAV 媒体类型标记长度无效"; return false; }
            file_.read(reinterpret_cast<char*>(media), sizeof(media));
            if (!file_ || readU32(media) != 1 || (readU32(media + 4) != 1 && readU32(media + 4) != 2)) {
                error_ = "WAV 媒体类型标记版本或类型无效"; return false;
            }
            taggedIq_ = readU32(media + 4) == 2;
            if (readU32(media + 4) == 1) {
                error_ = "这是解调后的音频 WAV，不能作为 IQ 录音载入；请使用音频播放器播放"; return false;
            }
        } else if (chunkIdEquals(chunk,"sdre")) {
            if (size<2 || size>4u*1024*1024 || !timelineJson.empty()) {error_="WAV 事件块长度无效或重复";return false;}
            timelineJson.resize(std::size_t(size));
            file_.read(timelineJson.data(),std::streamsize(size));
            if (!file_) {error_="WAV 事件块不完整";return false;}
        } else if (chunkIdEquals(chunk, "sdrf") && size == 40) {
            std::uint8_t anchor[40]{};
            file_.read(reinterpret_cast<char*>(anchor), sizeof(anchor));
            if (!file_) { error_ = "Incomplete RF recording anchor"; return false; }
            if (readU32(anchor) == 1 && readU32(anchor + 4) <= 1) {
                RecordedRfAnchor rf;
                rf.ppm = std::bit_cast<double>(readU64(anchor + 8));
                rf.sampleStart = readU64(anchor + 16);
                if (readU32(anchor + 4)) rf.deviceTimeNs = std::bit_cast<std::int64_t>(readU64(anchor + 24));
                rf.blockOffset = readU64(anchor + 32);
                if (std::isfinite(rf.ppm) && rf.blockOffset <= rf.sampleStart) info_.recordedRf = rf;
            }
        } else if (chunkIdEquals(chunk, "sdrx") && size >= 8) {
            std::uint8_t raw[8]{}; file_.read(reinterpret_cast<char*>(raw), 8);
            std::uint64_t bits = 0; for (unsigned b = 0; b < 8; ++b) bits |= std::uint64_t(raw[b]) << (b * 8);
            const auto center = std::bit_cast<double>(bits);
            if (validCenter(center)) { info_.centerFrequency = center; taggedIq_ = true; }
            info_.recordedIqProcessing.reset();
            if (size >= 16) {
                std::uint8_t processing[8]{};
                file_.read(reinterpret_cast<char*>(processing), sizeof(processing));
                const auto flags = readU32(processing + 4);
                if (file_ && readU32(processing) == 1 && (flags & ~7u) == 0) {
                    info_.recordedIqProcessing = IqProcessing{(flags & 1u) != 0, (flags & 2u) != 0, (flags & 4u) != 0};
                }
            }
        }
        position = payload + size + (size & 1u);
    }
    if (!haveFormat || !haveData) { error_ = "WAV 缺少 fmt 或 data 块"; return false; }
    if (channels_ < 2 || channels_ > 64 || channels_ % 2 || pair_ >= channels_ / 2) { error_ = "IQ WAV 需要成对的 I/Q 声道（最多 32 对）"; return false; }
    if (sampleRate_ < 1000.0 || sampleRate_ > 100.0e6) {
        error_ = "WAV 采样率必须在 1 kSa/s 至 100 MSa/s 范围内"; return false;
    }
    const std::string name = format_ == 3 ? "cf" + std::to_string(bitsPerSample_) + "_le" :
        format_ == 1 ? (bitsPerSample_ == 8 ? "cu8" : "ci" + std::to_string(bitsPerSample_) + "_le") : "";
    codec_ = iqFormat(name);
    if (!codec_) { error_ = "IQ WAV supports PCM8/16/24/32 and Float32/64"; return false; }
    bytesPerFrame_ = channels_ * (bitsPerSample_ / 8);
    if (declaredAlign != bytesPerFrame_) { error_ = "WAV blockAlign 与声道/位宽不一致"; return false; }
    if (dataBytes_ < bytesPerFrame_ || dataBytes_ % bytesPerFrame_ != 0) {
        error_ = "WAV data 为空或末尾 IQ 帧不完整"; return false;
    }
    if (!timelineJson.empty() && !decodeTimeline(timelineJson,timeline_,0,dataBytes_/bytesPerFrame_)) {
        error_="WAV 事件时间线无效";return false;
    }
    if (timeline_.empty() && info_.recordedRf) {
        const auto& anchor=*info_.recordedRf;
        RfBlockState rf{info_.centerFrequency,anchor.ppm,anchor.deviceTimeNs};
        rf.processing=info_.recordedIqProcessing.value_or(IqProcessing{});
        rf.indexExact=false;
        replay_.legacy=advanceRf(rf,anchor.blockOffset,sampleRate_);
    }
    info_.sampleRate = sampleRate_; dataRemaining_ = dataBytes_;
    file_.clear(); file_.seekg(static_cast<std::streamoff>(dataOffset_));
    return static_cast<bool>(file_);
}
bool WavIqSource::start(std::string* error) {
    if (!open_) { if (error) *error = error_; return false; }
    // A cancelled paced read may have prefetched the next block, even across
    // a loop boundary. Resume at the last sample position actually delivered.
    if (seekFrame(endOfStream() ? 0 : positionFrames_.load(std::memory_order_relaxed))) return true;
    if (error) *error = error_;
    return false;
}
bool WavIqSource::decode(const std::uint8_t* raw, std::size_t frames, cf32* dst) {
    if (codec_->decode(raw + pair_ * 2 * codec_->bytes, bytesPerFrame_, frames, dst)) return true;
    error_ = "IQ WAV 包含 NaN/Infinity 样本"; return false;
}
WavMediaHint WavIqSource::mediaHint() {
    if (taggedIq_) return WavMediaHint::TaggedIq;
    if (!open_) return WavMediaHint::Uncertain;
    // Probe several positions without changing the playback cursor, EOF or pacing.
    std::ifstream probe(path_, std::ios::binary);
    const auto frames = dataBytes_ / bytesPerFrame_;
    const auto n = static_cast<unsigned>(std::min<std::uint64_t>(frames / 3, 2048));
    if (n < 128) return WavMediaHint::Uncertain;
    std::vector<std::uint8_t> bytes(n * bytesPerFrame_);
    std::vector<cf32> block(n);
    int audio = 0, quadrature = 0;
    for (const auto offset : {std::uint64_t(0), (frames - n) / 2, frames - n}) {
        probe.seekg(static_cast<std::streamoff>(dataOffset_ + offset * bytesPerFrame_));
        if (!probe.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) ||
            !codec_->decode(bytes.data() + pair_ * 2 * codec_->bytes, bytesPerFrame_, n, block.data())) return WavMediaHint::Uncertain;
        std::complex<double> mean{};
        for (auto v : block) mean += std::complex<double>(v);
        mean /= n;
        double ii = 0, qq = 0, iq = 0;
        std::complex<double> lag{};
        for (unsigned i = 0; i < n; ++i) {
            const auto v = std::complex<double>(block[i]) - mean;
            ii += v.real()*v.real(); qq += v.imag()*v.imag(); iq += v.real()*v.imag();
            if (i) lag += v * std::conj(std::complex<double>(block[i-1]) - mean);
        }
        if (ii + qq < 1e-9 * n) continue;
        const double balance = std::min(ii, qq) / std::max(ii, qq);
        const double correlation = std::abs(iq) / std::sqrt(std::max(1e-30, ii * qq));
        if (balance < 0.005 || correlation > 0.88) ++audio;
        else if (balance > 0.7 && correlation < 0.12 && std::abs(lag.imag()) > 0.10 * (ii + qq)) ++quadrature;
    }
    if (audio >= 2 && !quadrature) return WavMediaHint::LikelyAudio;
    if (quadrature >= 2 && !audio) return WavMediaHint::LikelyIq;
    return WavMediaHint::Uncertain;
}
std::ptrdiff_t WavIqSource::read(cf32* dst, std::size_t maxSamples) {
    if (!open_) return -1;
    if (pacer_.cancelled() || maxSamples == 0) return 0;
    if (!dst) { error_ = "Missing WAV read buffer"; return -1; }
    maxSamples=replay_.prepare(timeline_,dataBytes_/bytesPerFrame_,dataRemaining_/bytesPerFrame_,maxSamples,sampleRate_,loop_);
    std::size_t produced = 0;
    bool atEnd = false;
    while (produced < maxSamples && !pacer_.cancelled()) {
        if (dataRemaining_ == 0) {
            if (!loop_) { atEnd = true; break; }
            file_.clear(); file_.seekg(static_cast<std::streamoff>(dataOffset_));
            dataRemaining_ = dataBytes_;
        }
        const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(
            {maxSamples - produced, dataRemaining_ / bytesPerFrame_, 65536}));
        if (wanted == 0) { error_ = "WAV IQ 数据对齐错误"; return -1; }
        scratch_.resize(wanted * bytesPerFrame_);
        file_.read(reinterpret_cast<char*>(scratch_.data()), static_cast<std::streamsize>(scratch_.size()));
        if (file_.gcount() != static_cast<std::streamsize>(scratch_.size())) {
            error_ = "WAV 读取失败：文件被截断或存储设备不可用"; return -1;
        }
        if (!decode(scratch_.data(), wanted, dst + produced)) return -1;
        produced += wanted; dataRemaining_ -= wanted * bytesPerFrame_;
    }
    if (!pacer_.wait(produced, sampleRate_, paced_)) return 0;
    positionFrames_.store((dataBytes_ - dataRemaining_) / bytesPerFrame_, std::memory_order_relaxed);
    eof_.store(atEnd, std::memory_order_release);
    return static_cast<std::ptrdiff_t>(produced);
}
std::ptrdiff_t WavIqSource::readBlock(cf32* dst,std::size_t n) {
    if (!open_) return -1;
    if (loop_) n=std::min<std::uint64_t>(n,(dataRemaining_ ? dataRemaining_ : dataBytes_)/bytesPerFrame_);
    return read(dst,n);
}
void WavIqSource::rewind() { (void)seek(0.0); }
bool WavIqSource::seek(double seconds) {
    if (!open_ || !std::isfinite(seconds)) return false;
    const auto frames = dataBytes_ / bytesPerFrame_;
    const auto frame = static_cast<std::uint64_t>(std::llround(std::clamp(seconds, 0.0, durationSeconds()) * sampleRate_));
    return seekFrame(std::min(frame, frames));
}
bool WavIqSource::seekFrame(std::uint64_t position) {
    file_.clear(); file_.seekg(static_cast<std::streamoff>(dataOffset_ + position * bytesPerFrame_));
    if (!file_) { error_ = "WAV 定位失败"; return false; }
    dataRemaining_ = dataBytes_ - position * bytesPerFrame_;
    positionFrames_.store(position, std::memory_order_relaxed);
    eof_.store(false, std::memory_order_release); pacer_.reset(); return true;
}
double WavIqSource::positionSeconds() const {
    return open_ ? static_cast<double>(positionFrames_.load(std::memory_order_relaxed)) / sampleRate_ : 0.0;
}
double WavIqSource::durationSeconds() const {
    return open_ ? static_cast<double>(dataBytes_ / bytesPerFrame_) / sampleRate_ : 0.0;
}
bool WavIqSource::setCenterFrequency(double hz) {
    if (!validCenter(hz)) return false;
    info_.centerFrequency = hz; return true;
}

bool readSdrIqHeader(const std::filesystem::path& path, RawIqSettings& settings, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    std::array<std::uint8_t, 32> header{};
    if (!file.read(reinterpret_cast<char*>(header.data()), header.size())) {
        error = "无法读取完整的 SDRangel I/Q 文件头";
        return false;
    }
    std::uint32_t crc = 0xffffffffu;
    for (unsigned i = 0; i < 28; ++i) {
        crc ^= header[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    if (~crc != readU32(header.data() + 28)) { error = "SDRangel I/Q 文件头 CRC 校验失败"; return false; }
    const auto rate = readU32(header.data());
    const auto center = readU64(header.data() + 4);
    const auto bits = readU32(header.data() + 20);
    if (bits != 16 && bits != 24) { error = "仅支持 SDRangel 的 16 位或 24 位 I/Q"; return false; }
    if (rate < 24000 || rate > 100000000 || center < 1 || center >= 10000000000ULL) {
        error = "SDRangel I/Q 文件的采样率或中心频率超出 SDRX 支持范围"; return false;
    }
    const unsigned frameBytes = bits == 16 ? 4 : 8;
    file.seekg(0, std::ios::end);
    const auto size = static_cast<std::streamoff>(file.tellg());
    if (size <= 32 || (size - 32) % frameBytes != 0) { error = "SDRangel 文件没有完整的 I/Q 样本"; return false; }
    settings = {static_cast<double>(rate), static_cast<double>(center), bits == 16 ? "ci16_le" : "ci24_in32_le", 32, 0, true};
    error.clear();
    return true;
}

RawIqSource::RawIqSource(std::filesystem::path path, RawIqSettings settings, bool loop, bool paced)
    : path_(std::move(path)), settings_(std::move(settings)), loop_(loop), paced_(paced) {
    const auto filename = path_.filename().u8string();
    info_.type = settings_.sdrangelContainer ? "sdriq" : "raw";
    info_.name = (settings_.sdrangelContainer ? "SDRangel I/Q · " : "RAW IQ · ") + std::string(reinterpret_cast<const char*>(filename.data()), filename.size());
    info_.sampleRate = settings_.sampleRate;
    info_.centerFrequency = settings_.centerFrequency;
    open_ = openFile();
}
bool RawIqSource::openFile() {
    if (!std::isfinite(settings_.sampleRate) || settings_.sampleRate < 1000.0 || settings_.sampleRate > 100.0e6) {
        error_ = "RAW 采样率必须在 1 kSa/s 至 100 MSa/s 范围内"; return false;
    }
    if (!validCenter(settings_.centerFrequency)) { error_ = "RAW 中心频率无效"; return false; }
    static constexpr IqSampleFormat sdrAngel24{"ci24_in32_le", 4, IqSampleFormat::SdrAngel24};
    codec_ = settings_.sdrangelContainer && settings_.format == sdrAngel24.name ? &sdrAngel24 : iqFormat(settings_.format);
    if (!codec_ || !settings_.channels || settings_.channels > 64 || settings_.channel >= settings_.channels) {
        error_ = "Unsupported IQ sample format or channel"; return false;
    }
    bytesPerFrame_ = codec_->bytes * 2 * settings_.channels;
    file_.open(path_, std::ios::binary);
    if (!file_) { error_ = "无法打开 RAW IQ 数据文件"; return false; }
    file_.seekg(0, std::ios::end);
    const auto end = file_.tellg();
    if (end < 0) { error_ = "无法读取 RAW IQ 文件长度"; return false; }
    const auto bytes = static_cast<std::uint64_t>(end);
    if (settings_.dataOffsetBytes > bytes || settings_.trailingBytes > bytes - settings_.dataOffsetBytes) {
        error_ = "RAW IQ 数据偏移或尾部长度超出文件范围"; return false;
    }
    dataBytes_ = bytes - settings_.dataOffsetBytes - settings_.trailingBytes;
    if (dataBytes_ < bytesPerFrame_ || dataBytes_ % bytesPerFrame_ != 0) {
        error_ = "RAW IQ 数据为空或末尾 I/Q 样本不完整"; return false;
    }
    if (settings_.legacyAnchor) {
        const auto& a=*settings_.legacyAnchor;
        info_.recordedRf=a;
        RfBlockState rf{info_.centerFrequency,a.ppm,a.deviceTimeNs};
        rf.indexExact=false;
        replay_.legacy=advanceRf(rf,a.blockOffset,settings_.sampleRate);
    }
    if (settings_.captureUtcNs) {
        if (!replay_.legacy) replay_.legacy=RfBlockState{settings_.centerFrequency};
        replay_.legacy->captureUtcNs=settings_.captureUtcNs;
        for (auto& event:settings_.timeline) if (!event.rf.captureUtcNs)
            event.rf.captureUtcNs=advanceRf(*replay_.legacy,event.offset,settings_.sampleRate).captureUtcNs;
    }
    if (!settings_.timeline.empty()) {
        const auto& first=settings_.timeline.front();
        if (settings_.timeline.back().offset>dataBytes_/bytesPerFrame_) {error_="IQ 事件时间线越界";return false;}
        if (!first.offset) {
            info_.recordedRf=RecordedRfAnchor{first.rf.ppm,first.sessionFrame,0,first.rf.deviceTimeNs};
            info_.recordedIqProcessing=first.rf.processing;
        }
    }
    dataRemaining_ = dataBytes_;
    file_.clear(); file_.seekg(static_cast<std::streamoff>(settings_.dataOffsetBytes));
    if (!file_) { error_ = "RAW IQ 文件定位失败"; return false; }
    return true;
}
bool RawIqSource::start(std::string* error) {
    if (!open_) { if (error) *error = error_; return false; }
    if (seekFrame(endOfStream() ? 0 : positionFrames_.load(std::memory_order_relaxed))) return true;
    if (error) *error = error_;
    return false;
}
bool RawIqSource::decode(const std::uint8_t* raw, std::size_t frames, cf32* dst) {
    if (codec_->decode(raw + settings_.channel * codec_->bytes * 2, bytesPerFrame_, frames, dst)) return true;
    error_ = "RAW IQ 浮点样本包含 NaN 或 Infinity"; return false;
}
std::ptrdiff_t RawIqSource::read(cf32* dst, std::size_t maxSamples) {
    if (!open_) return -1;
    if (pacer_.cancelled() || maxSamples == 0) return 0;
    if (!dst || maxSamples > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max())) {
        error_ = "RAW IQ 读取缓冲区无效"; return -1;
    }
    maxSamples=replay_.prepare(settings_.timeline,dataBytes_/bytesPerFrame_,dataRemaining_/bytesPerFrame_,maxSamples,settings_.sampleRate,loop_);
    std::size_t produced = 0;
    bool atEnd = false;
    while (produced < maxSamples) {
        if (pacer_.cancelled()) return 0;
        if (dataRemaining_ == 0) {
            if (!loop_) { atEnd = true; break; }
            // Keep both the pacing clock and concurrent stop request intact.
            // Public seek() starts a new playback epoch and is not appropriate
            // for an ordinary loop boundary inside an active read.
            file_.clear(); file_.seekg(static_cast<std::streamoff>(settings_.dataOffsetBytes));
            if (!file_) { error_ = "RAW IQ 循环定位失败"; return -1; }
            dataRemaining_ = dataBytes_;
        }
        // Bound temporary memory even when a caller asks for a very large read.
        const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(
            {maxSamples - produced, dataRemaining_ / bytesPerFrame_, 65536}));
        scratch_.resize(wanted * bytesPerFrame_);
        file_.read(reinterpret_cast<char*>(scratch_.data()), static_cast<std::streamsize>(scratch_.size()));
        if (file_.gcount() != static_cast<std::streamsize>(scratch_.size())) {
            error_ = "RAW IQ 读取失败：文件被截断或存储设备不可用"; return -1;
        }
        if (!decode(scratch_.data(), wanted, dst + produced)) return -1;
        produced += wanted; dataRemaining_ -= wanted * bytesPerFrame_;
    }
    if (!pacer_.wait(produced, settings_.sampleRate, paced_)) return 0;
    positionFrames_.store((dataBytes_ - dataRemaining_) / bytesPerFrame_, std::memory_order_relaxed);
    eof_.store(atEnd, std::memory_order_release);
    return static_cast<std::ptrdiff_t>(produced);
}
std::ptrdiff_t RawIqSource::readBlock(cf32* dst,std::size_t n) {
    if (!open_) return -1;
    if (loop_) n=std::min<std::uint64_t>(n,(dataRemaining_ ? dataRemaining_ : dataBytes_)/bytesPerFrame_);
    return read(dst,n);
}
void RawIqSource::rewind() { (void)seek(0.0); }
bool RawIqSource::seek(double seconds) {
    if (!open_ || !std::isfinite(seconds)) return false;
    const auto frames = dataBytes_ / bytesPerFrame_;
    // Clamp before converting to avoid overflow near the streamoff limit.
    const auto requested = std::round(std::clamp(seconds, 0.0, durationSeconds()) * settings_.sampleRate);
    return seekFrame(requested >= static_cast<double>(frames) ? frames : static_cast<std::uint64_t>(requested));
}
bool RawIqSource::seekFrame(std::uint64_t position) {
    file_.clear(); file_.seekg(static_cast<std::streamoff>(settings_.dataOffsetBytes + position * bytesPerFrame_));
    if (!file_) { error_ = "RAW IQ 定位失败"; return false; }
    dataRemaining_ = dataBytes_ - position * bytesPerFrame_;
    positionFrames_.store(position, std::memory_order_relaxed);
    eof_.store(false, std::memory_order_release); pacer_.reset(); return true;
}
double RawIqSource::positionSeconds() const {
    return open_ ? static_cast<double>(positionFrames_.load(std::memory_order_relaxed)) / settings_.sampleRate : 0.0;
}
double RawIqSource::durationSeconds() const {
    return open_ ? static_cast<double>(dataBytes_ / bytesPerFrame_) / settings_.sampleRate : 0.0;
}
bool RawIqSource::setCenterFrequency(double hz) {
    if (!validCenter(hz)) return false;
    info_.centerFrequency = settings_.centerFrequency = hz; return true;
}
} // namespace sdrx

