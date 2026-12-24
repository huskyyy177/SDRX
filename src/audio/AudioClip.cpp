#include "audio/AudioClip.h"
#include "core/WavRecorder.h"
#include "dsp/Resampler.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#ifdef _WIN32
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.MediaProperties.h>
#include <winrt/Windows.Media.Transcoding.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#endif

namespace sdrx {
namespace {
using Bytes = std::vector<std::uint8_t>;

#ifdef _WIN32
struct Apartment {
    Apartment() { winrt::init_apartment(); }
    ~Apartment() { winrt::uninit_apartment(); }
};

auto flacProfile(unsigned rate) {
    using namespace winrt::Windows::Media::MediaProperties;
    auto profile = MediaEncodingProfile::CreateFlac(AudioEncodingQuality::High);
    profile.Audio(AudioEncodingProperties::CreateFlac(rate,2,16));
    return profile;
}

// Both encoders must preserve the format and the exact number of stereo
// frames. The mandatory STREAMINFO block starts immediately after "fLaC".
void checkFlacFormat(std::span<const std::uint8_t> header, unsigned rate, std::uint64_t frames) {
    if (header.size() < 42 || std::memcmp(header.data(),"fLaC",4) ||
        (header[4]&127) || header[5] || header[6] || header[7]!=34)
        throw std::runtime_error("Missing FLAC STREAMINFO");
    std::uint64_t format = 0;
    for (int i=18; i<26; ++i) format = (format<<8) | header[i];
    if ((format>>44)!=rate || ((format>>41)&7)!=1 || ((format>>36)&31)!=15 ||
        (format&((1ull<<36)-1)) != frames)
        throw std::runtime_error("FLAC format or sample count changed");
}

// The Windows encoder runs entirely in memory. No helper executables,
// temporary uncompressed recordings or third-party DLL searches.
Bytes encodeFlac(const Bytes& wav, unsigned rate, std::size_t frames) {
    using namespace winrt::Windows::Storage::Streams;
    using namespace winrt::Windows::Media::MediaProperties;
    using namespace winrt::Windows::Media::Transcoding;
    Apartment apartment;

    InMemoryRandomAccessStream input, output;
    DataWriter writer(input.GetOutputStreamAt(0));
    writer.WriteBytes(wav);
    if (writer.StoreAsync().get() != wav.size()) throw std::runtime_error("Incomplete PCM input");
    writer.DetachStream();
    input.Seek(0);
    MediaTranscoder transcoder;
    const auto plan = transcoder.PrepareStreamTranscodeAsync(input,output,flacProfile(rate)).get();
    if (!plan.CanTranscode()) throw std::runtime_error("FLAC encoder unavailable");
    plan.TranscodeAsync().get();
    if (output.Size() <= 42 || output.Size() > 32*1024*1024) throw std::runtime_error("Invalid FLAC size");
    const auto bytes = static_cast<std::uint32_t>(output.Size());
    DataReader reader(output.GetInputStreamAt(0));
    if (reader.LoadAsync(bytes).get() != bytes) throw std::runtime_error("Incomplete FLAC output");
    Bytes result(bytes);
    reader.ReadBytes(result);
    checkFlacFormat(result,rate,frames);
    return result;
}
#endif
} // namespace

void encodeAudioFileFlac(const std::filesystem::path& wav, const std::filesystem::path& dest, std::uint64_t frames) {
#ifdef _WIN32
    using namespace winrt::Windows::Storage;
    using namespace winrt::Windows::Media::Transcoding;
    try {
        Apartment apartment;
        const auto input = StorageFile::GetFileFromPathAsync(wav.native()).get();
        const auto folder = StorageFolder::GetFolderFromPathAsync(dest.parent_path().native()).get();
        const auto output = folder.CreateFileAsync(dest.filename().native()+L".partial.flac",
                                                    CreationCollisionOption::GenerateUniqueName).get();
        try {
            MediaTranscoder transcoder;
            const auto plan = transcoder.PrepareFileTranscodeAsync(input, output, flacProfile(48000)).get();
            if (!plan.CanTranscode()) throw std::runtime_error("FLAC encoder unavailable");
            plan.TranscodeAsync().get();
            // Inspect STREAMINFO before removing the recoverable WAV. An
            // encoder that truncates at a container limit must not lose audio.
            {
                const auto stream = output.OpenReadAsync().get();
                Streams::DataReader reader(stream.GetInputStreamAt(0));
                std::array<std::uint8_t,42> header{};
                if (stream.Size() <= header.size() || reader.LoadAsync(42).get() != header.size())
                    throw std::runtime_error("Incomplete FLAC output");
                reader.ReadBytes(header);
                checkFlacFormat(header,48000,frames);
            }
            output.RenameAsync(dest.filename().native(), NameCollisionOption::FailIfExists).get();
        } catch (...) {
            try { output.DeleteAsync(StorageDeleteOption::PermanentDelete).get(); } catch (...) {}
            throw;
        }
    } catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
#else
    (void)wav;
    (void)dest;
    (void)frames;
    throw std::runtime_error("FLAC encoding requires Windows");
#endif
}

std::vector<std::uint8_t> encodeAudioClip(std::span<const audio::Stereo> samples, unsigned rate, bool flac,unsigned inputRate) {
    if (samples.empty() || inputRate<8000 || inputRate>192000 || samples.size() > 45*inputRate || rate < 8000 || rate > 192000)
        throw std::invalid_argument("Invalid audio clip length or sample rate");
    const auto frames = std::size_t(std::llround(samples.size()*double(rate)/inputRate));
    std::ostringstream header(std::ios::binary|std::ios::out);
    wav_detail::writeHeader(header, rate, 2, 0, frames*4, false, std::nullopt, WavEncoding::Pcm16);
    const auto prefix = header.str();
    Bytes result(prefix.size()+frames*4);
    std::memcpy(result.data(),prefix.data(),prefix.size());
    RationalResampler resampler(inputRate, rate);
    const auto delay = std::size_t(std::llround(resampler.outputDelayFrames()));
    const auto padding = std::size_t(std::ceil((delay+1)*double(inputRate)/rate));
    std::vector<float> mono(samples.size()+padding), converted;
    for (unsigned ch=0; ch<2; ++ch) {
        for (std::size_t i=0; i<samples.size(); ++i) mono[i] = ch ? samples[i].right : samples[i].left;
        resampler.reset();
        resampler.process(mono.data(),mono.size(),converted);
        if (converted.size()<frames+delay) throw std::runtime_error("Truncated resampler output");
        for (std::size_t i=0; i<frames; ++i) {
            const auto v = std::uint16_t(std::lround(32767.*std::clamp(converted[i+delay],-1.f,1.f)));
            const auto base = prefix.size()+4*i+2*ch;
            result[base] = std::uint8_t(v);
            result[base+1] = std::uint8_t(v>>8);
        }
    }
    if (!flac) return result;
#ifdef _WIN32
    try { return encodeFlac(result,rate,frames); }
    catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
#else
    throw std::runtime_error("FLAC encoding requires Windows");
#endif
}

} // namespace sdrx
