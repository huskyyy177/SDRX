#pragma once
#include "core/Types.h"
#include "dsp/Fft.h"
#include "radio/ReceiverBuffers.h"
#include <array>
#include <filesystem>
#include <optional>
#include <span>

namespace sdrx::radio {
enum class Observation { Hydrogen, Solar, Sid };
struct Measurement { double powerDb, peakHz, velocity, excessDb, elapsed; bool hasLine; std::string summary; };
class Observatory {
public:
    Observatory(Observation mode, double rate, double center, double bandwidth, double seconds, const std::filesystem::path& output);
    std::string error() const { return file_.error(); }
    void finish() { file_.finish(); }
    std::optional<Measurement> feed(std::span<const cf32> iq);
private:
    static constexpr size_t bins=512;
    const Observation mode_;
    const double rate_, center_, bandwidth_;
    const size_t windowCount_;
    Fft fft_{bins};
    std::array<cf32,bins> block_{};
    std::array<double,bins> sum_{};
    std::array<float,bins> hann_{};
    size_t pending_=0, count_=0;
    uint64_t samples_=0;
    double norm_=0, energy_=0;
    OrderedFileWriter file_;
    Measurement publish();
};
}
