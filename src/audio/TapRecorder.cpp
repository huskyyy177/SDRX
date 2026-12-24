#include "audio/TapRecorder.h"
#include "audio/AudioClip.h"
#include "core/WavRecorder.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <utility>

namespace sdrx {
namespace {
using audio::Boundary;
namespace fs = std::filesystem;
constexpr std::size_t frameBytes = 4;
constexpr unsigned sampleRate = 48000;

std::string waveHeader(std::uint64_t frames) {
    std::ostringstream bytes(std::ios::out | std::ios::binary);
    wav_detail::writeHeader(bytes, sampleRate, 2, 0, frames * frameBytes, false, std::nullopt, WavEncoding::Pcm16);
    return bytes.str();
}
} // namespace

TapRecorder::~TapRecorder() {
    stop();
    // thread_ is destroyed first and joins before the result or endpoint.
}

bool TapRecorder::start(const fs::path& path, bool flac, audio::Selection selection) {
    if (state() != State::Idle || path.empty() || !path.is_absolute()) return false;
    selection.reference = audio::Tap::Off;
    frames_ = 0;
    state_ = State::Recording;
    try {
        const auto input = stream_->subscribe(selection);
        thread_ = std::jthread([this,path,flac,input](std::stop_token stop) {
            try {
                write(stop, path, flac, input);
            } catch (const std::exception& e) {
                result_.error = e.what();
            }
            stream_->unsubscribe();
            state_.store(State::Done, std::memory_order_release);
        });
    } catch (const std::exception&) {
        stream_->unsubscribe();
        state_ = State::Idle;
        return false;
    }
    return true;
}

void TapRecorder::stop() {
    if (state() != State::Recording) return;
    stream_->unsubscribe();
    thread_.request_stop();
    auto expected = State::Recording;
    state_.compare_exchange_strong(expected,State::Finishing);
}

TapRecorder::Result TapRecorder::take() {
    if (state() != State::Done) return {};
    thread_ = {};
    state_ = State::Idle;
    return std::exchange(result_,{});
}

void TapRecorder::write(std::stop_token stop, const fs::path& path, bool flac, audio::Subscription input) {
    const auto losses = stream_->droppedFrames();
    // Never truncate an existing path. Keep a recoverable PCM file if Windows
    // cannot finish the lossless encoding or if the destination is occupied.
    if (fs::exists(path)) throw std::runtime_error("File already exists");
    auto wav = path;
    if (flac) wav += ".partial.wav";
    wav_detail::ExclusiveFile file;
    if (!file.open(wav)) throw std::runtime_error("Unable to create WAV file");
    result_.file = wav;
    const auto initial = waveHeader(0);
    if (file.write(initial.data(),initial.size()) != initial.size()) throw std::runtime_error("WAV header write failed");

    audio::Packet packet;
    std::array<std::uint8_t, audio::Packet::capacity*frameBytes> pcm{};
    std::uint64_t total = 0;
    auto last = std::chrono::steady_clock::now();
    for (;;) {
        if (!stream_->read(packet)) {
            if (stream_->droppedFrames() != losses) result_.endedBy = Boundary::Overflow;
            if (stop.stop_requested() || result_.endedBy != Boundary::None) break;
            if (std::chrono::steady_clock::now()-last > std::chrono::seconds(3)) {
                result_.endedBy = Boundary::SourceGap;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            continue;
        }
        if (packet.token != input.token) continue;
        last = std::chrono::steady_clock::now();
        if (packet.boundary != Boundary::None && !(packet.boundary == Boundary::Restart && !total)) {
            result_.endedBy = packet.boundary;
            break;
        }
        if (packet.first != total) { result_.endedBy = Boundary::Overflow; break; }
        std::size_t bytes = 0;
        for (unsigned i=0; i<packet.frames; ++i) {
            const auto v = packet.signal[i];
            if (!std::isfinite(v.left) || !std::isfinite(v.right)) {
                result_.endedBy = Boundary::InvalidSample;
                break;
            }
            if (std::max(std::abs(v.left),std::abs(v.right)) >= 1.f) ++result_.clipped;
            for (float x : {v.left, v.right}) {
                const auto word = std::uint16_t(std::lround(32767.*std::clamp(x,-1.f,1.f)));
                pcm[bytes++] = std::uint8_t(word);
                pcm[bytes++] = std::uint8_t(word>>8);
            }
        }
        const auto written = file.write(pcm.data(),bytes);
        total += written / frameBytes;
        frames_.store(total,std::memory_order_relaxed);
        if (written != bytes) {
            file.truncate(initial.size()+frameBytes*total);
            result_.error = "Audio file write failed";
            break;
        }
        if (result_.endedBy != Boundary::None) break;
    }
    stream_->unsubscribe();
    state_ = State::Finishing;
    const auto header = waveHeader(total);
    if (!file.rewind() || file.write(header.data(),header.size()) != header.size() || !file.close())
        throw std::runtime_error("WAV finalization failed");
    if (!total) {
        fs::remove(wav);
        result_.file.clear();
        if (result_.error.empty()) result_.error = "No contiguous audio received";
        return;
    }
    if (!flac || !result_.error.empty()) return;
    encodeAudioFileFlac(wav,path,total);
    result_.file = path;
    fs::remove(wav);
}

} // namespace sdrx
