#include "dsp/SignalClassifier.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>

using namespace sdrx;

namespace {
std::vector<cf32> tone(std::size_t count, double rate, double frequency, double amplitude = 0.5) {
    std::vector<cf32> samples(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double phase = kTwoPi * frequency * static_cast<double>(i) / rate;
        samples[i] = cf32(static_cast<float>(amplitude * std::cos(phase)),
                         static_cast<float>(amplitude * std::sin(phase)));
    }
    return samples;
}

std::vector<cf32> am(std::size_t count, double rate) {
    auto samples = tone(count, rate, 4000.0, 0.4);
    for (std::size_t i = 0; i < count; ++i)
        samples[i] *= static_cast<float>(1.0 + 0.6 * std::sin(kTwoPi * 1000.0 * static_cast<double>(i) / rate));
    return samples;
}

std::vector<cf32> fm(std::size_t count, double rate) {
    std::vector<cf32> samples(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double seconds = static_cast<double>(i) / rate;
        const double phase = kTwoPi * 4000.0 * seconds + 3.0 * std::sin(kTwoPi * 1000.0 * seconds);
        samples[i] = cf32(static_cast<float>(0.5 * std::cos(phase)), static_cast<float>(0.5 * std::sin(phase)));
    }
    return samples;
}

SignalEstimate classify(const std::vector<cf32>& samples, double rate = 48000.0) {
    SignalClassifier classifier(rate);
    classifier.process(samples.data(), samples.size());
    return classifier.estimate();
}
}

TEST_CASE("Signal classifier reports only a stable carrier candidate for an unmodulated tone", "[classifier]") {
    for (double frequency : {0.0, 4000.0, 23990.0, -23990.0}) {
        const auto result = classify(tone(4096, 48000.0, frequency));
        REQUIRE(result.ready);
        REQUIRE(result.kind == SignalKind::Cw);
        REQUIRE(result.confidence >= 0.5);
        REQUIRE(result.confidence < 1.0);
        REQUIRE(result.occupiedBandwidthHz >= 48000.0 / 4096);
        REQUIRE(result.occupiedBandwidthHz <= 6.0 * 48000.0 / 4096);
        REQUIRE(result.frequencyVariationHz < 2.0);
    }
}

TEST_CASE("Signal classifier distinguishes synthetic AM and FM features", "[classifier]") {
    const auto amplitudeModulated = classify(am(4096, 48000.0));
    REQUIRE(amplitudeModulated.ready);
    REQUIRE(amplitudeModulated.kind == SignalKind::Am);
    REQUIRE(amplitudeModulated.amplitudeVariation == Catch::Approx(0.6 / std::sqrt(2.0)).margin(0.01));
    REQUIRE(amplitudeModulated.occupiedBandwidthHz > 1900.0);
    REQUIRE(amplitudeModulated.occupiedBandwidthHz < 2150.0);

    const auto frequencyModulated = classify(fm(4096, 48000.0));
    REQUIRE(frequencyModulated.ready);
    REQUIRE(frequencyModulated.kind == SignalKind::Fm);
    REQUIRE(frequencyModulated.amplitudeVariation < 0.001);
    REQUIRE(frequencyModulated.frequencyVariationHz > 2000.0);
    REQUIRE(frequencyModulated.frequencyVariationHz < 2200.0);
    REQUIRE(frequencyModulated.occupiedBandwidthHz > 5000.0);
    REQUIRE(frequencyModulated.occupiedBandwidthHz < 12000.0);
}

TEST_CASE("Signal classifier does not claim a mode for silence or broadband noise", "[classifier]") {
    std::vector<cf32> samples(4096);
    const auto silent = classify(samples);
    REQUIRE(silent.ready);
    REQUIRE(silent.kind == SignalKind::Unknown);
    REQUIRE(silent.confidence == 0.0);
    REQUIRE(silent.occupiedBandwidthHz == 0.0);

    std::mt19937 generator(1423);
    std::normal_distribution<float> noise(0.0f, 0.1f);
    for (auto& sample : samples) sample = {noise(generator), noise(generator)};
    const auto noisy = classify(samples);
    REQUIRE(noisy.ready);
    REQUIRE(noisy.kind == SignalKind::Unknown);
    REQUIRE(noisy.confidence == 0.0);
    REQUIRE(noisy.occupiedBandwidthHz > 0.9 * 48000.0);
}

TEST_CASE("Signal classifier rejects band limited noise and random phase signals", "[classifier]") {
    std::vector<cf32> samples(4096);
    std::mt19937 generator(3911);
    std::uniform_real_distribution<double> phase(0.0, kTwoPi);
    std::uniform_real_distribution<double> frequency(-1800.0, 1800.0);
    // Many independent tones approximate narrow channel noise without relying
    // on the production channel filter or classifier internals.
    for (int component = 0; component < 100; ++component) {
        const double start = phase(generator), hz = frequency(generator);
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const double angle = start + kTwoPi * hz * static_cast<double>(i) / 48000.0;
            samples[i] += cf32(static_cast<float>(0.01 * std::cos(angle)), static_cast<float>(0.01 * std::sin(angle)));
        }
    }
    REQUIRE(classify(samples).kind == SignalKind::Unknown);
    for (auto& sample : samples) {
        const double angle = phase(generator);
        sample = cf32(static_cast<float>(0.5 * std::cos(angle)), static_cast<float>(0.5 * std::sin(angle)));
    }
    REQUIRE(classify(samples).kind == SignalKind::Unknown);
}

TEST_CASE("Signal classifier preserves estimates across arbitrary input block boundaries", "[classifier]") {
    const auto samples = fm(40000, 48000.0);
    const auto expected = classify(samples);
    SignalClassifier split;
    std::size_t offset = 0;
    for (std::size_t block = 1; offset < samples.size(); ++block) {
        const auto count = std::min(samples.size() - offset, (block * 137) % 2000 + 1);
        split.process(samples.data() + offset, count);
        offset += count;
    }
    const auto actual = split.estimate();
    REQUIRE(actual.ready);
    REQUIRE(actual.kind == expected.kind);
    REQUIRE(actual.confidence == Catch::Approx(expected.confidence));
    REQUIRE(actual.occupiedBandwidthHz == Catch::Approx(expected.occupiedBandwidthHz));
    REQUIRE(actual.frequencyVariationHz == Catch::Approx(expected.frequencyVariationHz));
}

TEST_CASE("Signal classifier resets stale suggestions when rate or tuning changes", "[classifier]") {
    SignalClassifier classifier;
    const auto carrier = tone(4096, 48000.0, 1000.0);
    classifier.process(carrier.data(), carrier.size());
    REQUIRE(classifier.estimate().kind == SignalKind::Cw);
    classifier.configure(96000.0);
    REQUIRE_FALSE(classifier.estimate().ready);
    REQUIRE(classifier.estimate().kind == SignalKind::Unknown);
    auto newSignal = am(4096, 96000.0);
    classifier.process(newSignal.data(), newSignal.size() - 1);
    REQUIRE_FALSE(classifier.estimate().ready);
    classifier.process(newSignal.data() + newSignal.size() - 1, 1);
    REQUIRE(classifier.estimate().kind == SignalKind::Am);
    classifier.reset();
    REQUIRE_FALSE(classifier.estimate().ready);
    REQUIRE(classifier.estimate().confidence == 0.0);
}

TEST_CASE("Signal classifier declines short high-rate observations and invalid input", "[classifier]") {
    REQUIRE_THROWS_AS(SignalClassifier(0.0), std::invalid_argument);
    REQUIRE_THROWS_AS(SignalClassifier(std::numeric_limits<double>::infinity()), std::invalid_argument);
    REQUIRE_THROWS_AS(SignalClassifier(100000001.0), std::invalid_argument);
    const auto highRate = classify(tone(4096, 3200000.0, 50000.0), 3200000.0);
    REQUIRE(highRate.ready);
    REQUIRE(highRate.kind == SignalKind::Unknown);
    REQUIRE(highRate.confidence == 0.0);

    SignalClassifier classifier;
    REQUIRE_NOTHROW(classifier.process(nullptr, 0));
    REQUIRE_THROWS_AS(classifier.process(nullptr, 1), std::invalid_argument);
    auto invalid = tone(4096, 48000.0, 1000.0);
    invalid[2000] = {std::numeric_limits<float>::quiet_NaN(), 0.0f};
    classifier.process(invalid.data(), invalid.size());
    REQUIRE_FALSE(classifier.estimate().ready);
    const auto valid = tone(4096, 48000.0, 1000.0);
    classifier.process(valid.data(), valid.size());
    REQUIRE(classifier.estimate().ready);
    REQUIRE(std::isfinite(classifier.estimate().confidence));
}

TEST_CASE("Classifier resolves discrete phase states and two held FSK tones at a carrier offset", "[classifier]") {
    constexpr double rate=48000;
    for (auto kind : {SignalKind::Bpsk, SignalKind::Qpsk, SignalKind::Fsk2}) {
        std::vector<cf32> data(4096); std::mt19937 random(73); unsigned symbol=0; double phase=.74;
        for (std::size_t i=0;i<data.size();++i) {
            if(i%24==0) symbol=random()%(kind==SignalKind::Qpsk ? 4 : 2);
            phase+=kTwoPi*(1700+(kind==SignalKind::Fsk2 ? (symbol ? 800 : -800) : 0))/rate;
            double angle=phase+(kind==SignalKind::Fsk2 ? 0 : symbol*kTwoPi/(kind==SignalKind::Qpsk ? 4 : 2));
            data[i]=std::polar(.5f,float(angle));
        }
        CAPTURE(signalKindName(kind)); REQUIRE(classify(data).kind==kind);
    }
}
