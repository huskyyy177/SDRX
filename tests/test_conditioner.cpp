#include "dsp/FmMultipathEqualizer.h"
#include <random>
#include "dsp/SignalConditioner.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

using namespace sdrx;

namespace {
double toneAmplitude(const std::vector<float>& samples, double frequency, std::size_t skip) {
    double re = 0.0, im = 0.0;
    for (std::size_t i = skip; i < samples.size(); ++i) {
        const double phase = kTwoPi * frequency * static_cast<double>(i) / kAudioSampleRate;
        re += samples[i] * std::cos(phase);
        im += samples[i] * std::sin(phase);
    }
    return 2.0 * std::hypot(re, im) / static_cast<double>(samples.size() - skip);
}

double residualNoisePower(const std::vector<float>& samples, double frequency, std::size_t skip) {
    double re = 0.0, im = 0.0;
    const std::size_t count = samples.size() - skip;
    for (std::size_t i = skip; i < samples.size(); ++i) {
        const double phase = kTwoPi * frequency * static_cast<double>(i) / kAudioSampleRate;
        re += samples[i] * std::cos(phase);
        im += samples[i] * std::sin(phase);
    }
    re *= 2.0 / count;
    im *= 2.0 / count;
    double power = 0.0;
    for (std::size_t i = skip; i < samples.size(); ++i) {
        const double phase = kTwoPi * frequency * static_cast<double>(i) / kAudioSampleRate;
        const double error = samples[i] - re * std::cos(phase) - im * std::sin(phase);
        power += error * error;
    }
    return power / count;
}
}

TEST_CASE("IQ blanker suppresses isolated impulses without changing a clean carrier", "[dsp][conditioner]") {
    std::vector<cf32> input(24000, cf32(0.3f, -0.4f));
    for (std::size_t i = 1000; i < input.size(); i += 137) input[i] = cf32(10.0f, -12.0f);
    IqNoiseBlanker blanker(240000.0);
    blanker.configure(240000.0, 8.0);
    blanker.process(input.data(), input.size());
    REQUIRE(blanker.blankedSamples() > 100);
    double maximumError = 0.0;
    for (const auto& value : input) maximumError = std::max(maximumError, double(std::abs(value - cf32(0.3f, -0.4f))));
    REQUIRE(maximumError < 1e-7);
}

TEST_CASE("IQ blanker admits a persistent amplitude change and is block independent", "[dsp][conditioner]") {
    std::vector<cf32> input(8000, cf32(0.002f, 0.001f));
    std::fill(input.begin() + 2000, input.end(), cf32(0.5f, 0.4f));
    input[2345] = cf32(100.0f, 50.0f);
    auto partitioned = input;
    IqNoiseBlanker whole(480000.0), pieces(480000.0);
    whole.process(input.data(), input.size());
    for (std::size_t pos = 0; pos < partitioned.size();) {
        const auto count = std::min<std::size_t>(17, partitioned.size() - pos);
        pieces.process(partitioned.data() + pos, count);
        pos += count;
    }
    REQUIRE(input == partitioned);
    REQUIRE(input[2010] == cf32(0.5f, 0.4f));
    REQUIRE(input[2345] == cf32(0.5f, 0.4f));
    REQUIRE(input.back() == cf32(0.5f, 0.4f));
}

TEST_CASE("Audio conditioner bypass is bit exact for mono and stereo", "[dsp][conditioner]") {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> random(-0.9f, 0.9f);
    std::vector<float> samples(6000);
    for (float& value : samples) value = random(rng);
    const auto original = samples;
    AudioConditioner conditioner;
    conditioner.process(samples.data(), samples.size());
    REQUIRE(samples == original);
    conditioner.process(samples.data(), samples.size() / 2, 2);
    REQUIRE(samples == original);
}

TEST_CASE("Audio notch rejects its selected tone and preserves a separated tone", "[dsp][conditioner]") {
    std::vector<float> samples(96000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double t = static_cast<double>(i) / kAudioSampleRate;
        samples[i] = static_cast<float>(0.4 * std::sin(kTwoPi * 1000.0 * t) +
                                        0.3 * std::sin(kTwoPi * 3000.0 * t));
    }
    SignalConditionerParams params;
    params.notchEnabled = true;
    params.notchHz = 1000;
    params.notchWidthHz = 100;
    AudioConditioner conditioner;
    conditioner.configure(params);
    conditioner.process(samples.data(), samples.size());
    REQUIRE(toneAmplitude(samples, 1000, 24000) < 0.001);
    REQUIRE(toneAmplitude(samples, 3000, 24000) > 0.295);
    REQUIRE(toneAmplitude(samples, 3000, 24000) < 0.305);
}

TEST_CASE("Spectral overlap add preserves delayed stereo at zero reduction", "[dsp][conditioner]") {
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> random(-0.8f, 0.8f);
    std::vector<float> samples(48000);
    for (float& value : samples) value = random(rng);
    const auto original = samples;
    AudioConditioner conditioner;
    SignalConditionerParams params;
    params.noiseReduction = true;
    params.noiseReductionStrength = 0.0;
    conditioner.configure(params);
    conditioner.process(samples.data(), samples.size() / 2, 2);
    const std::size_t delay = AudioConditioner::noiseReductionLatencyFrames() * 2;
    double maximumError = 0.0;
    for (std::size_t i = 0; i < delay; ++i) maximumError = std::max(maximumError, double(std::abs(samples[i])));
    for (std::size_t i = delay; i < samples.size(); ++i)
        maximumError = std::max(maximumError, double(std::abs(samples[i] - original[i - delay])));
    REQUIRE(maximumError < 1e-5);
}

TEST_CASE("Spectral noise reduction improves a noisy tone without suppressing the tone", "[dsp][conditioner]") {
    std::mt19937 rng(31415);
    std::normal_distribution<float> noise(0.0f, 0.12f);
    std::vector<float> samples(144000);
    for (std::size_t i = 0; i < samples.size(); ++i)
        samples[i] = static_cast<float>(0.3 * std::sin(kTwoPi * 1125.0 * i / kAudioSampleRate)) + noise(rng);
    const auto original = samples;
    SignalConditionerParams params;
    params.noiseReduction = true;
    params.noiseReductionStrength = 0.75;
    AudioConditioner conditioner;
    conditioner.configure(params);
    conditioner.process(samples.data(), samples.size());
    REQUIRE(toneAmplitude(samples, 1125, 48000) > 0.27);
    REQUIRE(residualNoisePower(samples, 1125, 48000) < residualNoisePower(original, 1125, 48000) * 0.55);
}

TEST_CASE("Stereo spectral processing is block independent and shares the channel gains", "[dsp][conditioner]") {
    std::mt19937 rng(211);
    std::normal_distribution<float> noise(0.0f, 0.1f);
    std::vector<float> whole(192000);
    for (std::size_t i = 0; i < whole.size() / 2; ++i) {
        whole[2 * i] = static_cast<float>(0.4 * std::sin(kTwoPi * 1500.0 * i / kAudioSampleRate)) + noise(rng);
        whole[2 * i + 1] = whole[2 * i] * -0.25f;
    }
    auto partitioned = whole;
    SignalConditionerParams params;
    params.noiseReduction = true;
    params.noiseReductionStrength = 0.5;
    params.notchEnabled = true;
    params.notchHz = 5000.0;
    AudioConditioner all, pieces;
    all.configure(params);
    pieces.configure(params);
    all.process(whole.data(), whole.size() / 2, 2);
    for (std::size_t pos = 0; pos < partitioned.size() / 2;) {
        const std::size_t count = std::min<std::size_t>(103, partitioned.size() / 2 - pos);
        pieces.process(partitioned.data() + pos * 2, count, 2);
        pos += count;
    }
    REQUIRE(whole == partitioned);
    double maximumError = 0.0;
    for (std::size_t i = 0; i < whole.size() / 2; ++i)
        maximumError = std::max(maximumError, double(std::abs(whole[i * 2 + 1] + 0.25f * whole[i * 2])));
    REQUIRE(maximumError < 1e-5);
}

TEST_CASE("Audio impulse blanking replaces both stereo samples for the configured pulse width", "[dsp][conditioner]") {
    AudioConditioner conditioner;
    SignalConditionerParams params;
    params.impulseBlanker = true;
    params.impulseThresholdDb = 12;
    params.impulsePulseUs = 20;
    params.impulseWindowMs = 30;
    conditioner.configure(params);
    float stereo[] = {0.03f, -0.03f, 0.9f, 0.1f, 0.9f, 0.1f};
    conditioner.process(stereo, 3, 2);
    REQUIRE(stereo[2] == 0.03f);
    REQUIRE(stereo[3] == -0.03f);
    REQUIRE(stereo[4] == 0.9f);
    REQUIRE(stereo[5] == 0.1f);
}

TEST_CASE("AGC levels a stereo signal and holds after a drop", "[dsp][conditioner]") {
    AudioConditioner conditioner;
    SignalConditionerParams params;
    params.agc = true;
    params.agcHang = true;
    params.agcDecayMs = 20;
    conditioner.configure(params);
    std::vector<float> stereo(4800 * 2);
    const auto feed = [&](float level) {
        for (std::size_t i = 0; i < stereo.size(); i += 2) { stereo[i] = level; stereo[i + 1] = -level / 2; }
        conditioner.process(stereo.data(), stereo.size() / 2, 2);
    };
    feed(0.5f);
    REQUIRE(std::abs(stereo[stereo.size() - 2] - 0.125f) < 0.001f);
    REQUIRE(std::abs(stereo.back() + 0.0625f) < 0.001f);
    feed(0.02f);
    REQUIRE(stereo[stereo.size() - 2] < 0.01f);
    for (int i = 0; i < 5; ++i) feed(0.02f);
    REQUIRE(std::abs(stereo[stereo.size() - 2] - 0.125f) < 0.001f);
}

TEST_CASE("Audio filter tracks user-selected cutoff frequencies on both channels", "[dsp][audio-filter]") {
    AudioConditioner filter;
    SignalConditionerParams p;
    p.audioFilter = true;
    const auto response = [&](double hz) {
        std::vector<float> stereo(2 * 24000), mono(24000);
        for (std::size_t i = 0; i < mono.size(); ++i) {
            stereo[2*i] = static_cast<float>(std::sin(kTwoPi * hz * i / kAudioSampleRate));
            stereo[2*i+1] = -stereo[2*i];
        }
        filter.configure(p);
        filter.process(stereo.data(), mono.size(), 2);
        for (std::size_t i = 0; i < mono.size(); ++i) {
            if (std::abs(stereo[2*i] + stereo[2*i+1]) > 1e-5f) FAIL("Stereo filter histories leaked across channels");
            mono[i] = stereo[2*i];
        }
        return toneAmplitude(mono, hz, 12000);
    };
    p.highpassHz = 40; p.lowpassHz = 12000;
    REQUIRE(response(12000) > 0.70);
    REQUIRE(response(12000) < 0.72);
    REQUIRE(response(200) > 0.95);
    p.highpassHz = 1000; p.lowpassHz = 3000;
    REQUIRE(response(12000) < 0.25);
    REQUIRE(response(200) < 0.22);
    REQUIRE(response(1800) > 0.7);
}

TEST_CASE("FM equalizer reduces envelope ripple of a delayed complex echo", "[conditioner]") {
    FmMultipathEqualizer eq; std::mt19937 gen(121); std::uniform_real_distribution<float> fm(-1.4f,1.4f);
    std::array<cf32,5> path{}; double phase=0, raw=0, rawSq=0, clean=0, cleanSq=0; unsigned count=0;
    for(unsigned i=0;i<100000;++i) {
        phase+=fm(gen); const cf32 wanted=std::polar(.6f,float(phase));
        cf32 received=wanted+cf32(.38f,.25f)*path[i%path.size()]; path[i%path.size()]=wanted;
        const double before=std::abs(received); eq.process(&received,1);
        if(i>=70000) {const double after=std::abs(received); raw+=before;rawSq+=before*before;clean+=after;cleanSq+=after*after;++count;}
    }
    const auto relativeVariance=[&](double sum,double squares){return count*squares/(sum*sum)-1;};
    REQUIRE(relativeVariance(clean,cleanSq)<.4*relativeVariance(raw,rawSq));
}

TEST_CASE("Live noise reduction toggles preserve valid stereo through priming and bypass","[conditioner]") {
    AudioConditioner filter;
    SignalConditionerParams params;
    params.noiseReductionStrength=0.;
    std::array<float,74> audio;
    for (int i=0;i<150;++i) {
        params.noiseReduction=(i>=5 && i<9) || (i>=11 && i<56) || (i>=58 && i<105);
        filter.configure(params);
        for (std::size_t j=0;j<audio.size();j+=2) {audio[j]=.125f;audio[j+1]=-.25f;}
        filter.process(audio.data(),audio.size()/2,2);
        for (std::size_t j=0;j<audio.size();j+=2) {
            REQUIRE(std::abs(audio[j]-.125f)<1e-5f);
            REQUIRE(std::abs(audio[j+1]+.25f)<1e-5f);
        }
    }
}
