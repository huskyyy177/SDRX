#include "dsp/RdsDecoder.h"

#include "core/Types.h"
#include "dsp/DspUtil.h"
#include "dsp/Fir.h"
#include "dsp/Resampler.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace sdrx {
namespace {
constexpr double kRdsSubcarrier = 57000.0;
constexpr double kBasebandRate = 19000.0;
constexpr std::size_t kSamplesPerBit = 16;
constexpr std::size_t kSamplesPerChip = kSamplesPerBit / 2;

// NRSC-4, 1.7 / IEC 62106: the transmitter and receiver each have the
// square-root of a 100% cosine roll-off response. Each data bit supplies a
// pair of opposite impulses at the 2375 chip/s rate. This is the beta=1
// root-raised-cosine impulse response, truncated to +/-8 chips.
std::vector<float> rdsMatchedFilter() {
    constexpr std::size_t length = 129;
    std::vector<float> taps(length);
    double sum = 0.0;
    for (std::size_t i = 0; i < length; ++i) {
        const double t = (static_cast<double>(i) - (length - 1) * 0.5) /
                         static_cast<double>(kSamplesPerChip);
        const double value = std::abs(std::abs(t) - 0.25) < 1.0e-9
            ? 1.0 : 4.0 * std::cos(kTwoPi * t) / (std::numbers::pi * (1.0 - 16.0 * t * t));
        taps[i] = static_cast<float>(value);
        sum += value;
    }
    for (auto& tap : taps) tap = static_cast<float>(tap / sum);
    return taps;
}
}

struct RdsDecoder::Impl {
    struct TimingCandidate {
        RdsGroupDecoder groups;
        cf32 previous{};
        bool havePrevious = false;
        std::uint64_t seenGroups = 0;
        std::uint64_t lastGroupSample = 0;
    };

    explicit Impl(double rate) : inputRate(rate), usable(rate >= 120000.0) {
        if (!usable) return;
        oscillator.setFrequency(rate, kRdsSubcarrier);
        // Decimate the translated complex signal in bounded stages before
        // applying the narrow channel filter. This keeps the RDS work small
        // even when the demodulator is operating at several MSa/s.
        while (rate >= 48000.0) {
            const auto factor = static_cast<unsigned>(std::min(8.0, std::floor(rate / 24000.0)));
            const double nextRate = rate / factor;
            decimators.push_back(std::make_unique<ComplexDecimator>(
                designLowpass(16u * factor + 1u, nextRate * 0.40 / rate,
                              WindowType::BlackmanHarris), factor));
            rate = nextRate;
        }
        const std::size_t taps = static_cast<std::size_t>(std::ceil(8.0 * rate / 1600.0)) | 1u;
        channelFilter = std::make_unique<ComplexDecimator>(
            designLowpass(taps, 2700.0 / rate, WindowType::BlackmanHarris), 1);
        realResampler = std::make_unique<RationalResampler>(rate, kBasebandRate, 2600.0);
        imagResampler = std::make_unique<RationalResampler>(rate, kBasebandRate, 2600.0);
        matchedFilter = std::make_unique<ComplexDecimator>(rdsMatchedFilter(), 1);
    }

    void reset() {
        oscillator.reset();
        for (auto& stage : decimators) stage->reset();
        if (channelFilter) channelFilter->reset();
        if (realResampler) realResampler->reset();
        if (imagResampler) imagResampler->reset();
        if (matchedFilter) matchedFilter->reset();
        for (auto& candidate : candidates) {
            candidate.groups.reset();
            candidate.previous = {};
            candidate.havePrevious = false;
            candidate.seenGroups = candidate.lastGroupSample = 0;
        }
        chipDelay.fill({});
        sampleIndex = 0;
        selected = -1;
        std::lock_guard lock(snapshotMutex);
        published = {};
    }

    void consume(cf32 value) {
        const auto chipPosition = static_cast<std::size_t>(sampleIndex % kSamplesPerChip);
        const cf32 symbol = value - chipDelay[chipPosition];
        chipDelay[chipPosition] = value;
        const auto timing = static_cast<std::size_t>(sampleIndex % kSamplesPerBit);
        auto& candidate = candidates[timing];
        if (candidate.havePrevious) {
            // Complex differential detection cancels the unknown suppressed
            // carrier phase, including the standard's in-phase/quadrature
            // pilot relationships. A +/-6 Hz carrier error rotates by only
            // 1.8 degrees between successive data bits.
            const float correlation = (symbol * std::conj(candidate.previous)).real();
            candidate.groups.pushBit(std::isfinite(correlation) && correlation < 0.0f);
            const auto good = candidate.groups.goodGroups();
            if (good != candidate.seenGroups) {
                candidate.seenGroups = good;
                candidate.lastGroupSample = sampleIndex;
            }
        }
        candidate.previous = std::isfinite(symbol.real()) && std::isfinite(symbol.imag()) ? symbol : cf32{};
        candidate.havePrevious = true;
        ++sampleIndex;
    }

    void publish() {
        // A bank of timing phases acquires without requiring a pilot tone.
        // CRC-valid groups decide the timing, rather than signal magnitude.
        // Keep the current phase while it works; another phase takes over
        // as transmitter/sample clocks drift. This receiver intentionally
        // performs detection only: it does not guess or repair bad blocks.
        const auto recent = [this](const TimingCandidate& c) {
            return c.groups.synced() && c.seenGroups > 0 &&
                   sampleIndex - c.lastGroupSample < static_cast<std::uint64_t>(kBasebandRate * 0.6);
        };
        if (selected < 0 || !recent(candidates[static_cast<std::size_t>(selected)])) {
            int best = -1;
            for (std::size_t i = 0; i < candidates.size(); ++i) {
                if (!recent(candidates[i])) continue;
                if (best < 0 || candidates[i].lastGroupSample >
                              candidates[static_cast<std::size_t>(best)].lastGroupSample)
                    best = static_cast<int>(i);
            }
            selected = best;
        }
        RdsSnapshot next;
        if (selected >= 0) next = candidates[static_cast<std::size_t>(selected)].groups.status();
        std::lock_guard lock(snapshotMutex);
        published = std::move(next);
    }

    void process(const float* input, std::size_t count) {
        if (!usable || !input || count == 0) return;
        // Bound working storage independently of the caller's block size.
        constexpr std::size_t maxBlock = 8192;
        for (std::size_t position = 0; position < count; position += maxBlock) {
            const std::size_t block = std::min(maxBlock, count - position);
            mixed.resize(block);
            for (std::size_t i = 0; i < block; ++i) {
                const float sample = input[position + i];
                mixed[i] = {std::isfinite(sample) ? sample : 0.0f, 0.0f};
            }
            oscillator.mixInPlace(mixed.data(), mixed.size());
            const std::vector<cf32>* stageInput = &mixed;
            for (std::size_t stage = 0; stage < decimators.size(); ++stage) {
                auto& output = (stage % 2 == 0) ? stageA : stageB;
                decimators[stage]->process(stageInput->data(), stageInput->size(), output);
                stageInput = &output;
            }
            channelFilter->process(stageInput->data(), stageInput->size(), baseband);
            realInput.resize(baseband.size());
            imagInput.resize(baseband.size());
            for (std::size_t i = 0; i < baseband.size(); ++i) {
                realInput[i] = baseband[i].real();
                imagInput[i] = baseband[i].imag();
            }
            realResampler->process(realInput.data(), realInput.size(), realOutput);
            imagResampler->process(imagInput.data(), imagInput.size(), imagOutput);
            symbols.resize(std::min(realOutput.size(), imagOutput.size()));
            for (std::size_t i = 0; i < symbols.size(); ++i)
                symbols[i] = {realOutput[i], imagOutput[i]};
            matchedFilter->process(symbols.data(), symbols.size(), matched);
            for (const cf32 sample : matched) consume(sample);
        }
        publish();
    }

    double inputRate;
    bool usable;
    Nco oscillator;
    std::vector<std::unique_ptr<ComplexDecimator>> decimators;
    std::unique_ptr<ComplexDecimator> channelFilter;
    std::unique_ptr<RationalResampler> realResampler;
    std::unique_ptr<RationalResampler> imagResampler;
    std::unique_ptr<ComplexDecimator> matchedFilter;
    std::vector<cf32> mixed, stageA, stageB, baseband, symbols, matched;
    std::vector<float> realInput, imagInput, realOutput, imagOutput;
    std::array<cf32, kSamplesPerChip> chipDelay{};
    std::array<TimingCandidate, kSamplesPerBit> candidates{};
    std::uint64_t sampleIndex = 0;
    int selected = -1;
    mutable std::mutex snapshotMutex;
    RdsSnapshot published;
};

RdsDecoder::RdsDecoder(double multiplexSampleRate) {
    if (!std::isfinite(multiplexSampleRate) || multiplexSampleRate <= 0.0)
        throw std::invalid_argument("RDS multiplex rate must be finite and positive");
    impl_ = std::make_unique<Impl>(multiplexSampleRate);
}
RdsDecoder::~RdsDecoder() = default;
void RdsDecoder::process(const float* multiplex, std::size_t count) { impl_->process(multiplex, count); }
void RdsDecoder::reset() { impl_->reset(); }
RdsSnapshot RdsDecoder::snapshot() const {
    std::lock_guard lock(impl_->snapshotMutex);
    return impl_->published;
}
bool RdsDecoder::supported() const { return impl_->usable; }

} // namespace sdrx
