#pragma once
#include "dsp/Fir.h"
#include "dsp/Fft.h"
#include "dsp/ZoomSpectrum.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace sdrx {
enum class ProbeTap : unsigned { Off, InputIf, FilteredIf, ProcessedIf, Audio, Mpx, Fine, Vector, Zoom, Ofdm, Count };
constexpr unsigned tapBit(ProbeTap tap) { return tap == ProbeTap::Off ? 0 : 1u << static_cast<unsigned>(tap); }
struct ProbeFormat {
    double rate{}, tunedHz{}, bandwidth{}, shift{};
    int mode{};
    bool operator==(const ProbeFormat&) const = default;
};
struct ProbeReading {
    std::vector<cf32> samples;
    ProbeFormat format;
    double rate{}, energy{};
    std::uint64_t count{}, generation{}, end{};
};
// One DSP writer, one UI reader. Sampling has bounded storage. FFTs run on the
// reader, and power integration uses all samples from the requested tap.
class ChannelProbe {
public:
    static constexpr std::size_t fftSize = 2048, fineSize = 256, vectorSize = 16384;
    static constexpr std::size_t ofdmSize = 32768;
    void request(unsigned mask, ProbeTap integrate = ProbeTap::Off, ZoomSettings zoom = {});
    ProbeReading take(ProbeTap tap);
    void reset(); // DSP thread
    void beginBlock(ProbeFormat format);
    bool wants(ProbeTap tap) const { return (active_ & tapBit(tap)) != 0; }
    void complex(ProbeTap tap, const cf32* data, std::size_t count);
    void real(ProbeTap tap, const float* data, std::size_t frames, unsigned channels);
    void fine(const cf32* data, std::size_t count);
private:
    struct Capture {
        std::vector<cf32> partial;
        std::size_t skip = 0;
        std::uint64_t cursor = 0;
        ProbeReading ready;
    };
    template<class Sample> void collect(ProbeTap tap, std::size_t count, double rate, Sample sample);
    std::array<Capture, static_cast<unsigned>(ProbeTap::Count)> captures_;
    std::mutex mutex_;
    std::atomic<std::uint64_t> request_{}; // epoch | integration tap | tap mask
    std::uint64_t applied_ = 0, streamGeneration_ = 0;
    unsigned active_ = 0;
    ProbeFormat format_;
    ZoomSettings requestedZoom_;
    std::optional<ZoomDdc> zoom_;
    Nco fineMixer_;
    std::vector<ComplexDecimator> decimators_;
    std::vector<cf32> scratch_[2];
    double fineRate_ = 0;
};
struct ProbeSpectrum {
    std::vector<float> db;
    double firstHz{}, binHz{}, peakHz{}, peakDb{}, snrDb{};
    bool snrValid = false;
    std::optional<double> channelDb, occupiedHz;
    struct ToneMetrics { double thd, thdn, sinad, sfdr; };
    std::optional<ToneMetrics> tone;
};
class ProbeTransform {
public:
    explicit ProbeTransform(std::size_t size);
    ProbeSpectrum measure(const ProbeReading& reading, ProbeTap tap);
    ProbeSpectrum measure(std::span<const cf32> samples, double rate, const ProbeFormat& format, ProbeTap tap);
private:
    Fft fft_;
    std::optional<RealFft> realFft_;
    std::vector<float> realWork_;
    std::vector<float> window_;
    std::vector<cf32> work_;
    double scale_, noiseBandwidthBins_;
};
} // namespace sdrx
