#include "dsp/IqCorrection.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

using namespace sdrx;

namespace {
std::vector<cf32> unbalancedTone(std::size_t count, double rate, double frequency) {
    std::vector<cf32> result(count);
    for (std::size_t n = 0; n < count; ++n) {
        const double phase = kTwoPi * frequency * static_cast<double>(n) / rate;
        result[n] = {static_cast<float>(0.1 + 0.45 * std::cos(phase)),
                     static_cast<float>(-0.08 + 0.30 * std::sin(phase) + 0.09 * std::cos(phase))};
    }
    return result;
}

double complexToneAmplitude(const std::vector<cf32>& samples, double rate, double frequency,
                            std::size_t skip) {
    std::complex<double> sum{};
    for (std::size_t n = skip; n < samples.size(); ++n) {
        const double phase = -kTwoPi * frequency * static_cast<double>(n) / rate;
        sum += std::complex<double>(samples[n]) * std::polar(1.0, phase);
    }
    return std::abs(sum) / static_cast<double>(samples.size() - skip);
}
}

TEST_CASE("IQ correction removes DC and rejects a gain and phase imbalance image", "[dsp][iq]") {
    constexpr double rate = 48000.0, tone = 3000.0;
    auto input = unbalancedTone(96000, rate, tone);
    const auto original = input;
    IqCorrection correction;
    correction.process(input.data(), input.size(), rate, true, false);
    const std::size_t skip = 48000;
    const double originalImage = complexToneAmplitude(original, rate, -tone, skip);
    const double correctedImage = complexToneAmplitude(input, rate, -tone, skip);
    const double wanted = complexToneAmplitude(input, rate, tone, skip);
    REQUIRE(correctedImage < originalImage * 0.03);
    REQUIRE(wanted > 0.36);
    REQUIRE(wanted < 0.42);
    REQUIRE(complexToneAmplitude(input, rate, 0.0, skip) < 1e-5);
}

TEST_CASE("IQ correction state is independent of source block partitioning", "[dsp][iq]") {
    auto whole = unbalancedTone(48000, 48000.0, 7311.0);
    auto pieces = whole;
    IqCorrection a, b;
    a.process(whole.data(), whole.size(), 48000.0, true, true);
    for (std::size_t offset = 0; offset < pieces.size();) {
        const auto count = std::min<std::size_t>(1 + (offset * 13) % 503, pieces.size() - offset);
        b.process(pieces.data() + offset, count, 48000.0, true, true);
        offset += count;
    }
    REQUIRE(whole == pieces);
}

TEST_CASE("Spectrum inversion swaps sidebands and correction bypass preserves samples", "[dsp][iq]") {
    auto input = unbalancedTone(4096, 48000.0, 3000.0);
    const auto original = input;
    IqCorrection correction;
    correction.process(input.data(), input.size(), 48000.0, false, false);
    REQUIRE(input == original);
    correction.process(input.data(), input.size(), 48000.0, false, true);
    for (std::size_t n = 0; n < input.size(); ++n) REQUIRE(input[n] == std::conj(original[n]));
    REQUIRE(complexToneAmplitude(input, 48000.0, -3000.0, 0)
        == Catch::Approx(complexToneAmplitude(original, 48000.0, 3000.0, 0)));
    correction.process(input.data(), input.size(), 48000.0, false, true);
    REQUIRE(input == original);
}

TEST_CASE("IQ correction stays finite during silence, real input, and invalid samples", "[dsp][iq]") {
    IqCorrection correction;
    std::vector<cf32> samples(48000);
    correction.process(samples.data(), samples.size(), 48000.0, true, false);
    REQUIRE(std::all_of(samples.begin(), samples.end(), [](cf32 sample) { return sample == cf32{}; }));
    for (std::size_t n = 0; n < samples.size(); ++n)
        samples[n] = {static_cast<float>(0.4 * std::sin(kTwoPi * 1000.0 * n / 48000.0)), 0.0f};
    samples[17] = {std::numeric_limits<float>::infinity(), 0.0f};
    samples[18] = {0.0f, std::numeric_limits<float>::quiet_NaN()};
    correction.process(samples.data(), samples.size(), 48000.0, true, false);
    REQUIRE(std::all_of(samples.begin(), samples.end(), [](cf32 sample) {
        return std::isfinite(sample.real()) && std::isfinite(sample.imag()) && std::abs(sample) < 1.0f;
    }));
}

TEST_CASE("Toggling IQ correction resets its learned calibration", "[dsp][iq]") {
    IqCorrection reused, fresh;
    auto training = unbalancedTone(48000, 48000.0, 3000.0);
    reused.process(training.data(), training.size(), 48000.0, true, false);
    auto bypass = unbalancedTone(100, 48000.0, 3000.0);
    const auto reference = bypass;
    reused.process(bypass.data(), bypass.size(), 48000.0, false, false);
    REQUIRE(bypass == reference);
    auto expected = unbalancedTone(10000, 48000.0, 7000.0);
    auto actual = expected;
    reused.process(actual.data(), actual.size(), 48000.0, true, false);
    fresh.process(expected.data(), expected.size(), 48000.0, true, false);
    REQUIRE(actual == expected);
}
