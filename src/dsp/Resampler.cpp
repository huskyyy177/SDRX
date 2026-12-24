#include "dsp/Resampler.h"
#include "dsp/DspUtil.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>
#include <stdexcept>

namespace sdrx {
namespace {
// Retain at most four small tables across bandwidth/mode reconfiguration. The
// cache has a hard bound and never retains sample history or source buffers.
struct CoefficientEntry {
    double cutoff;
    std::size_t taps, phases;
    std::shared_ptr<const std::vector<float>> values;
};
std::shared_ptr<const std::vector<float>> coefficientTable(double cutoff, std::size_t taps,
                                                        std::size_t phases) {
    static std::mutex mutex;
    static std::deque<CoefficientEntry> cache;
    auto lookup=[&]() -> std::shared_ptr<const std::vector<float>> {
        for (auto it = cache.begin(); it != cache.end(); ++it) {
            if (it->cutoff == cutoff && it->taps == taps && it->phases == phases) {
                auto entry = *it;
                cache.erase(it);
                cache.push_front(entry);
                return entry.values;
            }
        }
        return {};
    };
    {
        std::lock_guard lock(mutex);
        if (auto hit=lookup()) return hit;
    }
    // Building a fractional table can take much longer than a receiver block.
    // Concurrent reconfiguration must not stall readers of unrelated tables.
    auto values = std::make_shared<std::vector<float>>((phases + 1) * taps);
    const auto window = makeWindow(taps, WindowType::BlackmanHarris);
    const double delay = static_cast<double>(taps - 1) * 0.5;
    for (std::size_t phase = 0; phase <= phases; ++phase) {
        const double fraction = static_cast<double>(phase) / phases;
        double sum = 0.0;
        for (std::size_t tap = 0; tap < taps; ++tap) {
            const double x = static_cast<double>(tap) - delay + fraction;
            const double sinc = std::abs(x) < 1.0e-12 ? 2.0 * cutoff
                : std::sin(kTwoPi * cutoff * x) / (kPi * x);
            const float value = static_cast<float>(sinc * window[tap]);
            (*values)[phase * taps + tap] = value;
            sum += value;
        }
        for (std::size_t tap = 0; tap < taps; ++tap)
            (*values)[phase * taps + tap] = static_cast<float>((*values)[phase * taps + tap] / sum);
    }
    std::lock_guard lock(mutex);
    if (auto hit=lookup()) return hit;
    cache.push_front({cutoff, taps, phases, values});
    if (cache.size() > 4) cache.pop_back();
    return values;
}
}

RationalResampler::RationalResampler(double inputRate, double outputRate, double cutoffHz)
    : inputRate_(inputRate), outputRate_(outputRate), fractionalInputRate_(inputRate) {
    if (!std::isfinite(inputRate) || !std::isfinite(outputRate) || inputRate <= 0.0 || outputRate <= 0.0
        || !std::isfinite(cutoffHz) || !std::isfinite(inputRate / outputRate))
        throw std::invalid_argument("Resampler rates must be finite and positive, with a finite cutoff");
    bypass_ = cutoffHz <= 0.0 && std::abs(inputRate - outputRate) <= inputRate * 1.0e-12;
    if (bypass_) return;
    realDot_ = detail::firKernels().real;
    blendedDot_ = detail::firKernels().blended;
    const double minimumRate = std::min(inputRate, outputRate);
    const double cutoff = cutoffHz > 0.0 ? std::min(cutoffHz, minimumRate * 0.45) : minimumRate * 0.45;
    while (fractionalInputRate_ / outputRate > 4.0) {
        DecimationStage stage;
        stage.factor = static_cast<unsigned>(std::min(8.0, std::floor(fractionalInputRate_ / outputRate / 2.0)));
        const double nextRate = fractionalInputRate_ / stage.factor;
        // Suppress aliases entering the final wanted audio band. Intermediate
        // rates remain >= 2*outputRate, leaving a broad, inexpensive transition.
        const double transition = nextRate - 2.0 * cutoff;
        const auto taps = static_cast<std::size_t>(std::ceil(8.0 * fractionalInputRate_ / transition)) | 1u;
        stage.taps = designLowpass(std::max<std::size_t>(31, taps), 0.5 / stage.factor,
                                  WindowType::BlackmanHarris);
        stage.history.assign(stage.taps.size() * 2, 0.0f);
        stages_.push_back(std::move(stage));
        fractionalInputRate_ = nextRate;
    }
    tapCount_ = std::max<std::size_t>(97, static_cast<std::size_t>(
        std::ceil(96.0 * std::max(1.0, fractionalInputRate_ / outputRate))) | 1u);
    coefficients_ = coefficientTable(cutoff / fractionalInputRate_, tapCount_, kPhases);
    history_.assign(tapCount_ * 2, 0.0f);
}

double RationalResampler::outputDelayFrames() const {
    if (bypass_) return 0.;
    double rate = inputRate_, seconds = 0;
    for (const auto& stage : stages_) {
        seconds += double(stage.taps.size()-1)/(2.*rate);
        rate /= stage.factor;
    }
    seconds += double(tapCount_-1)/(2.*fractionalInputRate_);
    return seconds*outputRate_;
}

std::size_t RationalResampler::coefficientBytes() const {
    std::size_t count = coefficients_ ? coefficients_->size() : 0;
    for (const auto& stage : stages_) count += stage.taps.size();
    return count * sizeof(float);
}

void RationalResampler::DecimationStage::reset() {
    std::fill(history.begin(), history.end(), 0.0f);
    position = 0;
    phase = 0;
}

void RationalResampler::DecimationStage::process(const float* input, std::size_t count,
                                                std::vector<float>& output, detail::RealDot dot) {
    output.clear();
    output.reserve(count / factor + 1);
    const std::size_t length = taps.size();
    for (std::size_t i = 0; i < count; ++i) {
        position = position == 0 ? length - 1 : position - 1;
        history[position] = history[position + length] = input[i];
        if (phase == 0) output.push_back(dot(taps.data(), history.data() + position, length));
        if (++phase == factor) phase = 0;
    }
}

void RationalResampler::reset() {
    for (auto& stage : stages_) stage.reset();
    std::fill(history_.begin(), history_.end(), 0.0f);
    historyPosition_ = 0;
    inputCount_ = outputIndex_ = originalInputCount_ = deliveredOutputCount_ = 0;
    pendingOutput_.clear();
}

void RationalResampler::alignSilenceTo(const RationalResampler& other) {
    if (this==&other) return;
    if (inputRate_!=other.inputRate_ || outputRate_!=other.outputRate_ || bypass_!=other.bypass_ ||
        stages_.size()!=other.stages_.size() || tapCount_!=other.tapCount_)
        throw std::invalid_argument("Mismatched sample clocks");
    reset();
    for (std::size_t i=0;i<stages_.size();++i) stages_[i].phase=other.stages_[i].phase;
    inputCount_=other.inputCount_; outputIndex_=other.outputIndex_;
    originalInputCount_=other.originalInputCount_; deliveredOutputCount_=other.deliveredOutputCount_;
    pendingOutput_.assign(other.pendingOutput_.size(),0.f);
}

void RationalResampler::processFractional(const float* input, std::size_t count, std::vector<float>& output) {
    output.clear();
    output.reserve(static_cast<std::size_t>(std::ceil(count * outputRate_ / fractionalInputRate_)) + 2);
    for (std::size_t i = 0; i < count; ++i) {
        historyPosition_ = historyPosition_ == 0 ? tapCount_ - 1 : historyPosition_ - 1;
        history_[historyPosition_] = history_[historyPosition_ + tapCount_] = input[i];
        ++inputCount_;
        for (;;) {
            const long double position = static_cast<long double>(outputIndex_)
                * static_cast<long double>(fractionalInputRate_) / static_cast<long double>(outputRate_);
            const auto base = static_cast<std::uint64_t>(std::floor(position + 1.0e-10L));
            if (base >= inputCount_) break;
            const double fraction = std::clamp(static_cast<double>(position - base), 0.0, 1.0);
            const double phasePosition = fraction * kPhases;
            const auto phase = std::min(kPhases - 1, static_cast<std::size_t>(phasePosition));
            const float blend = static_cast<float>(phasePosition - phase);
            const float* a = coefficients_->data() + phase * tapCount_;
            output.push_back(blendedDot_(a, a + tapCount_, blend, history_.data() + historyPosition_, tapCount_));
            ++outputIndex_;
        }
    }
}

void RationalResampler::process(const float* input, std::size_t count, std::vector<float>& output) {
    output.clear();
    if (count == 0) return;
    if (bypass_) { output.assign(input, input + count); return; }
    if (stages_.empty()) { processFractional(input, count, output); return; }
    originalInputCount_ += count;
    const float* stageInput = input;
    std::size_t stageCount = count;
    for (std::size_t i = 0; i < stages_.size(); ++i) {
        auto& buffer = i % 2 == 0 ? stageA_ : stageB_;
        stages_[i].process(stageInput, stageCount, buffer, realDot_);
        stageInput = buffer.data();
        stageCount = buffer.size();
    }
    processFractional(stageInput, stageCount, fractionalOutput_);
    pendingOutput_.insert(pendingOutput_.end(), fractionalOutput_.begin(), fractionalOutput_.end());
    // Integer stages emit a sample at t=0, then every D inputs. Retain any
    // fractional output belonging to a future original input timestamp, so
    // duration and output timing are identical for arbitrary block boundaries.
    const auto allowed = static_cast<std::uint64_t>(std::ceil(
        static_cast<long double>(originalInputCount_) * outputRate_ / inputRate_ - 1.0e-10L));
    const auto available = static_cast<std::size_t>(std::min<std::uint64_t>(
        pendingOutput_.size(), allowed - deliveredOutputCount_));
    output.assign(pendingOutput_.begin(), pendingOutput_.begin() + available);
    pendingOutput_.erase(pendingOutput_.begin(), pendingOutput_.begin() + available);
    deliveredOutputCount_ += available;
}

} // namespace sdrx
