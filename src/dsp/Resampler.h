#pragma once

#include "dsp/Simd.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace sdrx {

// Streaming band-limited resampling. Large rate changes use short integer
// decimators before a bounded fractional table; rates need not be integers.
class RationalResampler {
public:
    RationalResampler(double inputRate, double outputRate, double cutoffHz = 0.0);
    void reset();
    // Start a muted branch at the exact output phase of an identically
    // configured companion, without copying any of its signal history.
    void alignSilenceTo(const RationalResampler& other);
    void process(const float* input, std::size_t count, std::vector<float>& output);
    bool bypass() const { return bypass_; }
    double inputRate() const { return inputRate_; }
    double outputRate() const { return outputRate_; }
    double outputDelayFrames() const; // Linear-phase group delay in output samples
    std::size_t coefficientBytes() const;
    std::size_t decimationStages() const { return stages_.size(); }

private:
    struct DecimationStage {
        unsigned factor = 1, phase = 0;
        std::size_t position = 0;
        std::vector<float> taps, history;
        void reset();
        void process(const float* input, std::size_t count, std::vector<float>& output,
                     detail::RealDot dot);
    };
    void processFractional(const float* input, std::size_t count, std::vector<float>& output);
    double inputRate_ = 0.0, outputRate_ = 0.0, fractionalInputRate_ = 0.0;
    bool bypass_ = false;
    std::size_t tapCount_ = 0;
    static constexpr std::size_t kPhases = 256;
    std::shared_ptr<const std::vector<float>> coefficients_;
    std::vector<float> history_;
    std::size_t historyPosition_ = 0;
    std::uint64_t inputCount_ = 0, outputIndex_ = 0;
    std::uint64_t originalInputCount_ = 0, deliveredOutputCount_ = 0;
    std::vector<DecimationStage> stages_;
    std::vector<float> stageA_, stageB_, fractionalOutput_, pendingOutput_;
    detail::RealDot realDot_ = nullptr;
    detail::BlendedDot blendedDot_ = nullptr;
};

} // namespace sdrx
