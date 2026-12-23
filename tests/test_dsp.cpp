#include "dsp/Demodulator.h"
#include "dsp/DspUtil.h"
#include "dsp/Fir.h"
#include "dsp/Resampler.h"
#include "dsp/Simd.h"
#include "dsp/Fft.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <numbers>
#include <random>
#include <string>
#include <vector>
#include <chrono>
#include <iostream>

using namespace sdrx;

namespace {

double goertzelAmplitude(const std::vector<float>& samples, double sampleRate, double frequency,
                         std::size_t skip = 0) {
    if (skip >= samples.size()) {
        return 0.0;
    }
    const double omega = 2.0 * std::numbers::pi * frequency / sampleRate;
    const double coefficient = 2.0 * std::cos(omega);
    double s1 = 0.0;
    double s2 = 0.0;
    for (std::size_t i = skip; i < samples.size(); ++i) {
        const double s0 = samples[i] + coefficient * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double power = s1 * s1 + s2 * s2 - coefficient * s1 * s2;
    return 2.0 * std::sqrt(std::max(0.0, power)) / static_cast<double>(samples.size() - skip);
}

std::vector<cf32> makeNfmSignal(double sampleRate, double seconds, double offset, double deviation,
                                double tone) {
    const std::size_t count = static_cast<std::size_t>(sampleRate * seconds);
    std::vector<cf32> signal(count);
    double phase = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        const double message = std::sin(2.0 * std::numbers::pi * tone * t);
        phase += 2.0 * std::numbers::pi * (offset + deviation * message) / sampleRate;
        signal[i] = cf32(0.4f * static_cast<float>(std::cos(phase)),
                         0.4f * static_cast<float>(std::sin(phase)));
    }
    return signal;
}

} // namespace

TEST_CASE("NCO brings a positive offset carrier to DC", "[dsp]") {
    constexpr double rate = 240000.0;
    constexpr double offset = 10000.0;
    std::vector<cf32> signal(4800);
    for (std::size_t i = 0; i < signal.size(); ++i) {
        const double angle = 2.0 * std::numbers::pi * offset * static_cast<double>(i) / rate;
        signal[i] = cf32(0.5f * static_cast<float>(std::cos(angle)),
                         0.5f * static_cast<float>(std::sin(angle)));
    }

    Nco nco(rate, offset);
    nco.mixInPlace(signal.data(), signal.size());

    double real = 0.0;
    double imag = 0.0;
    for (std::size_t i = 100; i < signal.size(); ++i) {
        real += signal[i].real();
        imag += signal[i].imag();
    }
    const double n = static_cast<double>(signal.size() - 100);
    REQUIRE(std::abs(real / n - 0.5) < 0.01);
    REQUIRE(std::abs(imag / n) < 0.01);
}

TEST_CASE("Complex decimator preserves a constant signal", "[dsp]") {
    const std::vector<float> taps = designLowpass(65, 0.08);
    ComplexDecimator decimator(taps, 5);
    std::vector<cf32> input(2000, cf32(1.0f, 0.0f));
    std::vector<cf32> output;
    decimator.process(input.data(), input.size(), output);

    REQUIRE(output.size() == input.size() / 5);
    REQUIRE(std::abs(output.back().real() - 1.0f) < 0.001f);
    REQUIRE(std::abs(output.back().imag()) < 0.001f);
}

TEST_CASE("Rational resampler converts 50k to 48k without losing a tone", "[dsp][resampler]") {
    constexpr double inputRate = 50000.0;
    constexpr double outputRate = 48000.0;
    constexpr double tone = 1000.0;
    std::vector<float> input(50000);
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<float>(std::sin(2.0 * std::numbers::pi * tone * static_cast<double>(i)
                                               / inputRate));
    }

    RationalResampler resampler(inputRate, outputRate);
    std::vector<float> output;
    resampler.process(input.data(), input.size(), output);

    REQUIRE(output.size() == 48000);
    const double amplitude = goertzelAmplitude(output, outputRate, tone, 500);
    REQUIRE(amplitude > 0.85);
    REQUIRE(amplitude < 1.15);
}

TEST_CASE("NFM demodulator recovers the 1 kHz tone", "[dsp][demod]") {
    constexpr double rate = 240000.0;
    constexpr double audioRate = 48000.0;
    const std::vector<cf32> signal = makeNfmSignal(rate, 1.5, 25000.0, 2500.0, 1000.0);

    DemodParams params;
    params.mode = DemodMode::Nfm;
    params.offsetHz = 25000.0;
    params.bandwidthHz = 12500.0;
    params.volume = 1.0;
    params.squelchDb = -140.0;
    params.deemphasis = false;

    Demodulator demodulator(rate, params);
    std::vector<float> audio;
    std::vector<float> allAudio;
    for (std::size_t offset = 0; offset < signal.size(); offset += 4096) {
        const std::size_t count = std::min<std::size_t>(4096, signal.size() - offset);
        demodulator.process(signal.data() + offset, count, audio);
        allAudio.insert(allAudio.end(), audio.begin(), audio.end());
    }

    REQUIRE(allAudio.size() == 72000);
    for (float value : allAudio) {
        REQUIRE(std::isfinite(value));
    }
    const double amplitude = goertzelAmplitude(allAudio, audioRate, 1000.0, 4800);
    REQUIRE(amplitude > 0.15);
    REQUIRE(demodulator.channelRate() == 48000.0);
}

namespace {
std::vector<float> demodulateChunks(Demodulator& demod, const std::vector<cf32>& iq,
                                    std::size_t block = 4096) {
    std::vector<float> all;
    std::vector<float> audio;
    for (std::size_t position = 0; position < iq.size(); position += block) {
        demod.process(iq.data() + position, std::min(block, iq.size() - position), audio);
        all.insert(all.end(), audio.begin(), audio.end());
    }
    return all;
}

std::vector<cf32> complexTone(double rate, double seconds, double frequency, float amplitude = 0.4f) {
    std::vector<cf32> iq(static_cast<std::size_t>(std::llround(rate * seconds)));
    for (std::size_t i = 0; i < iq.size(); ++i) {
        const double phase = kTwoPi * frequency * static_cast<double>(i) / rate;
        iq[i] = amplitude * cf32(static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase)));
    }
    return iq;
}
}

TEST_CASE("Empty decimator output never replays IF to channel decoders", "[dsp][demod][if]") {
    Demodulator demod(2048000);
    std::vector<cf32> input(4096, cf32{.5f, 0});
    std::vector<float> audio;
    demod.processStereo(input.data(), input.size(), audio);
    REQUIRE_FALSE(demod.processedIf().empty());
    SECTION("empty subband") {
        demod.processStereo(nullptr, 0, audio);
    }
    SECTION("one sample between decimation instants") {
        demod.processStereo(input.data(), 1, audio);
    }
    REQUIRE(audio.empty());
    REQUIRE(demod.processedIf().empty());
}

TEST_CASE("Channel IF stays centered while the audio BFO restores the tone", "[dsp][demod][if]") {
    constexpr double rate = 192000;
    for (auto mode : {DemodMode::Usb, DemodMode::Lsb, DemodMode::Cw}) {
        CAPTURE(demodModeName(mode));
        DemodParams p;
        p.mode = mode;
        p.offsetHz = 12000;
        p.bandwidthHz = 3000;
        p.squelchEnabled = false;
        const double shift = mode == DemodMode::Cw ? 0 : mode == DemodMode::Usb ? 1500 : -1500;
        Demodulator demod(rate, p);
        const auto audio = demodulateChunks(demod, complexTone(rate, .25, p.offsetHz + shift));
        const auto& iq = demod.processedIf();
        REQUIRE(iq.size() > 100);
        std::complex<double> sum{};
        for (auto value : iq) sum += std::complex<double>(value);
        CHECK(std::abs(sum) / iq.size() > .39);
        CHECK(goertzelAmplitude(audio, demod.audioRate(), shift ? std::abs(shift) : p.cwShiftHz, 3000) > .7);
    }
}

TEST_CASE("All demodulation names round trip including lowercase", "[dsp][demod]") {
    for (const auto mode : {DemodMode::Nfm, DemodMode::Am, DemodMode::Wfm, DemodMode::Usb,
                            DemodMode::Lsb, DemodMode::Cw, DemodMode::Dsb, DemodMode::Raw}) {
        const std::string name = demodModeName(mode);
        REQUIRE(demodModeFromString(name) == mode);
        std::string lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        REQUIRE(demodModeFromString(lower) == mode);
    }
}

TEST_CASE("Fractional resampler preserves exact duration and stream boundaries", "[dsp][resampler]") {
    for (const double rate : {44100.0, 62500.0, 1000000.0 / 21.0, 2000000.0 / 41.0,
                              156250.0 / 3.0}) {
        CAPTURE(rate);
        const auto count = static_cast<std::size_t>(rate * 0.8);
        std::vector<float> input(count);
        for (std::size_t i = 0; i < count; ++i) {
            input[i] = static_cast<float>(std::sin(kTwoPi * 1000.0 * i / rate));
        }
        RationalResampler whole(rate, 48000.0);
        RationalResampler streamed(rate, 48000.0);
        std::vector<float> reference;
        whole.process(input.data(), input.size(), reference);
        const auto expected = static_cast<std::size_t>(std::ceil(count * 48000.0 / rate));
        REQUIRE(std::abs(static_cast<long long>(reference.size()) - static_cast<long long>(expected)) <= 1);
        REQUIRE(goertzelAmplitude(reference, 48000.0, 1000.0, 4800) > 0.98);
        std::vector<float> output, chunk;
        std::size_t position = 0;
        while (position < count) {
            const std::size_t length = std::min(count - position, 1 + (position * 37) % 700);
            streamed.process(input.data() + position, length, chunk);
            output.insert(output.end(), chunk.begin(), chunk.end());
            position += length;
        }
        REQUIRE(output.size() == reference.size());
        REQUIRE(output == reference);
    }
}

TEST_CASE("Resampler rejects content above output Nyquist", "[dsp][resampler]") {
    constexpr double rate = 96000.0;
    std::vector<float> input(48000);
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<float>(std::sin(kTwoPi * 30000.0 * i / rate));
    }
    RationalResampler resampler(rate, 48000.0);
    std::vector<float> output;
    resampler.process(input.data(), input.size(), output);
    REQUIRE(output.size() == 24000);
    REQUIRE(goertzelAmplitude(output, 48000.0, 18000.0, 4800) < 0.001);
}

TEST_CASE("RF squelch closes weak noise and opens a strong silent carrier", "[dsp][squelch]") {
    DemodParams p;
    p.offsetHz = 0;
    p.squelchDb = -50;
    p.deemphasis = false;
    Demodulator demod(240000.0, p);
    std::mt19937 generator(17);
    std::normal_distribution<float> noise(0, 0.0001f);
    std::vector<cf32> iq(240000 / 2);
    for (auto& value : iq) value = cf32(noise(generator), noise(generator));
    const auto audio = demodulateChunks(demod, iq);
    REQUIRE(demod.channelPowerDb() < -80.0f);
    REQUIRE_FALSE(demod.squelchOpen());
    REQUIRE(std::all_of(audio.begin(), audio.end(), [](float value) { return value == 0.0f; }));

    demodulateChunks(demod, complexTone(240000, 0.25, 0));
    REQUIRE(demod.channelPowerDb() > -9.0f);
    REQUIRE(demod.squelchOpen());

    // A carrier between the opening and closing thresholds must hold open.
    demodulateChunks(demod, complexTone(240000, 0.2, 0, static_cast<float>(std::pow(10.0, -51.0 / 20.0))));
    REQUIRE(demod.squelchOpen());
    demodulateChunks(demod, complexTone(240000, 0.08, 0, 0.0001f));
    REQUIRE(demod.squelchOpen());
    demodulateChunks(demod, complexTone(240000, 0.2, 0, 0.0001f));
    REQUIRE_FALSE(demod.squelchOpen());
}

TEST_CASE("Demodulation accepts single-sample blocks", "[dsp][demod]") {
    DemodParams p;
    p.offsetHz = 0;
    p.squelchDb = -140;
    Demodulator demod(240000, p);
    const auto audio = demodulateChunks(demod, complexTone(240000, 0.1, 0), 1);
    REQUIRE(audio.size() == 4800);
    REQUIRE(std::all_of(audio.begin(), audio.end(), [](float value) { return std::isfinite(value); }));
}

TEST_CASE("Multistage channel filtering preserves narrow bands at high IQ rates", "[dsp][demod]") {
    for (double rate : {1000000.0, 1920000.0, 2000000.0, 10000000.0}) {
        CAPTURE(rate);
        DemodParams p;
        p.mode = DemodMode::Dsb;
        p.offsetHz = 0;
        p.bandwidthHz = 1500;
        p.squelchDb = -140;
        Demodulator demod(rate, p);
        const auto wanted = demodulateChunks(demod, complexTone(rate, 0.15, 0, 0.1f));
        REQUIRE(std::abs(demod.channelPowerDb() + 20.0f) < 0.1f);
        REQUIRE(std::abs(static_cast<long long>(wanted.size()) - 7200) <= 1);
        demod.reset();
        demodulateChunks(demod, complexTone(rate, 0.15, 10000, 0.1f));
        REQUIRE(demod.channelPowerDb() < -80.0f);
        demod.reset();
        // This blocker would fold into the wanted 300 Hz region without
        // correctly designed anti-alias filters in the decimation stages.
        demodulateChunks(demod, complexTone(rate, 0.15, demod.channelRate() + 300, 0.1f));
        REQUIRE(demod.channelPowerDb() < -80.0f);
    }
}

TEST_CASE("AM envelope demodulation recovers modulation", "[dsp][demod]") {
    auto iq = complexTone(240000, 0.5, 25000, 0.3f);
    for (std::size_t i = 0; i < iq.size(); ++i) {
        iq[i] *= static_cast<float>(1.0 + 0.5 * std::sin(kTwoPi * 1000.0 * i / 240000.0));
    }
    DemodParams p;
    p.mode = DemodMode::Am;
    p.squelchDb = -140;
    Demodulator demod(240000, p);
    const auto audio = demodulateChunks(demod, iq);
    const double amplitude = goertzelAmplitude(audio, 48000, 1000, 4800);
    REQUIRE(amplitude > 0.30);
    REQUIRE(amplitude < 0.36);
}

TEST_CASE("WFM mono recovers broadcast deviation and removes stereo pilot", "[dsp][demod]") {
    constexpr double rate = 240000;
    std::vector<cf32> iq(120000);
    double phase = 0;
    for (std::size_t i = 0; i < iq.size(); ++i) {
        const double message = 0.6 * std::sin(kTwoPi * 1000.0 * i / rate)
                             + 0.1 * std::sin(kTwoPi * 19000.0 * i / rate);
        phase += kTwoPi * 75000.0 * message / rate;
        iq[i] = 0.4f * cf32(static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase)));
    }
    DemodParams p;
    p.mode = DemodMode::Wfm;
    p.offsetHz = 0;
    p.bandwidthHz = 200000;
    p.squelchDb = -140;
    p.deemphasis = false;
    Demodulator demod(rate, p);
    const auto audio = demodulateChunks(demod, iq);
    REQUIRE(audio.size() == 24000);
    REQUIRE(goertzelAmplitude(audio, 48000, 1000, 4800) > 0.55);
    REQUIRE(goertzelAmplitude(audio, 48000, 19000, 4800) < 0.002);
}

TEST_CASE("USB and LSB reject the opposite sideband", "[dsp][demod]") {
    for (auto mode : {DemodMode::Usb, DemodMode::Lsb}) {
        CAPTURE(demodModeName(mode));
        const double direction = mode == DemodMode::Usb ? 1.0 : -1.0;
        auto iq = complexTone(240000, 0.5, 25000 + direction * 1000, 0.2f);
        const auto other = complexTone(240000, 0.5, 25000 - direction * 2000, 0.2f);
        for (std::size_t i = 0; i < iq.size(); ++i) iq[i] += other[i];
        DemodParams p;
        p.mode = mode;
        p.bandwidthHz = 3000;
        p.squelchDb = -140;
        Demodulator demod(240000, p);
        const auto audio = demodulateChunks(demod, iq);
        REQUIRE(goertzelAmplitude(audio, 48000, 1000, 4800) > 0.35);
        REQUIRE(goertzelAmplitude(audio, 48000, 2000, 4800) < 0.002);
    }
}

TEST_CASE("CW generates an audible beat and DSB recovers both sidebands", "[dsp][demod]") {
    DemodParams p;
    p.mode = DemodMode::Cw;
    p.bandwidthHz = 500;
    p.squelchDb = -140;
    Demodulator cw(240000, p);
    const auto cwAudio = demodulateChunks(cw, complexTone(240000, 0.4, 25000, 0.2f));
    REQUIRE(goertzelAmplitude(cwAudio, 48000, 700, 4800) > 0.35);

    auto iq = complexTone(240000, 0.4, 25000, 0.2f);
    for (std::size_t i = 0; i < iq.size(); ++i) {
        iq[i] *= static_cast<float>(std::cos(kTwoPi * 1000.0 * i / 240000.0));
    }
    p.mode = DemodMode::Dsb;
    p.bandwidthHz = 6000;
    Demodulator dsb(240000, p);
    const auto dsbAudio = demodulateChunks(dsb, iq);
    REQUIRE(goertzelAmplitude(dsbAudio, 48000, 1000, 4800) > 0.35);
}

TEST_CASE("Master volume belongs after plugins rather than inside demodulation", "[dsp][demod]") {
    DemodParams p;
    p.squelchDb = -140;
    p.volume = 0.0;
    const auto iq = makeNfmSignal(240000, 0.2, 25000, 2500, 1000);
    Demodulator mutedParameter(240000, p);
    p.volume = 1.0;
    Demodulator fullParameter(240000, p);
    REQUIRE(demodulateChunks(mutedParameter, iq) == demodulateChunks(fullParameter, iq));
}

TEST_CASE("Squelch can be bypassed and restored without losing its threshold", "[dsp][squelch]") {
    DemodParams p;
    p.squelchDb = 0.0;
    p.deemphasis = false;
    const auto iq = makeNfmSignal(240000, 0.4, 25000, 2500, 1000);
    Demodulator demod(240000, p);
    const auto closed = demodulateChunks(demod, iq);
    REQUIRE_FALSE(demod.squelchOpen());
    REQUIRE(goertzelAmplitude(closed, 48000, 1000, 4800) < 0.00001);
    p.squelchEnabled = false;
    demod.setParams(p);
    const auto open = demodulateChunks(demod, iq);
    REQUIRE(demod.squelchOpen());
    REQUIRE(demod.params().squelchDb == 0.0);
    REQUIRE(goertzelAmplitude(open, 48000, 1000, 4800) > 0.15);
    p.squelchEnabled = true;
    demod.setParams(p);
    const auto closedAgain = demodulateChunks(demod, iq);
    REQUIRE_FALSE(demod.squelchOpen());
    REQUIRE(goertzelAmplitude(closedAgain, 48000, 1000, 14400) < 0.002);
}

TEST_CASE("CW pitch changes live without moving the RF channel", "[dsp][demod]") {
    DemodParams p;
    p.mode = DemodMode::Cw;
    p.bandwidthHz = 500;
    p.squelchEnabled = false;
    Demodulator cw(240000, p);
    const auto iq = complexTone(240000, 0.3, 25000, 0.2f);
    const auto initial = demodulateChunks(cw, iq);
    REQUIRE(goertzelAmplitude(initial, 48000, 700, 4800) > 0.35);
    p.cwShiftHz = 1200;
    cw.setParams(p);
    const auto changed = demodulateChunks(cw, iq);
    REQUIRE(changed.size() == initial.size());
    REQUIRE(goertzelAmplitude(changed, 48000, 1200, 4800) > 0.35);
    REQUIRE(goertzelAmplitude(changed, 48000, 700, 4800) < 0.002);
    REQUIRE(cw.params().offsetHz == 25000.0);
}

TEST_CASE("RAW emits independent I and Q at 48 kHz with their complex phase intact", "[dsp][demod][raw]") {
    DemodParams p;
    p.mode = DemodMode::Raw;
    p.offsetHz = 0;
    p.bandwidthHz = 24000;
    p.squelchEnabled = false;
    // These audio-only effects must not alter an external decoder's IQ.
    p.noiseReduction = true;
    p.notchEnabled = true;
    p.notchHz = 1000;
    auto iq = complexTone(240000, 0.5, 1000, 0.3f);
    const auto lower = complexTone(240000, 0.5, -3000, 0.15f);
    for (std::size_t i = 0; i < iq.size(); ++i) iq[i] += lower[i];
    Demodulator whole(240000, p), streamed(240000, p);
    std::vector<float> reference, output, chunk;
    whole.processStereo(iq.data(), iq.size(), reference);
    for (std::size_t offset = 0; offset < iq.size(); offset += 137) {
        streamed.processStereo(iq.data() + offset, std::min<std::size_t>(137, iq.size() - offset), chunk);
        output.insert(output.end(), chunk.begin(), chunk.end());
    }
    REQUIRE(reference.size() == 48000);
    REQUIRE(output == reference);
    const auto amplitude = [&](double frequency) {
        std::complex<double> sum{};
        const std::size_t frames = output.size() / 2, skip = 4800;
        for (std::size_t i = skip; i < frames; ++i)
            sum += std::complex<double>(output[i * 2], output[i * 2 + 1])
                * std::polar(1.0, -kTwoPi * frequency * i / 48000.0);
        return std::abs(sum) / static_cast<double>(frames - skip);
    };
    REQUIRE(amplitude(1000) > 0.28);
    REQUIRE(amplitude(-3000) > 0.14);
    REQUIRE(amplitude(-1000) < 0.002);
    REQUIRE(amplitude(3000) < 0.002);

    whole.reset();
    iq.assign(24000, cf32(0.0f, 0.2f));
    whole.processStereo(iq.data(), iq.size(), output);
    REQUIRE(std::abs(output[output.size() - 2]) < 1.0e-7f);
    REQUIRE(std::abs(output.back() - 0.2f) < 0.001f);
}

TEST_CASE("Synchronous AM retains sidebands when the carrier selectively fades", "[dsp][demod][am]") {
    constexpr double rate = 240000;
    auto iq = complexTone(rate, 1.1, 25080, 1.0f);
    for (std::size_t i = 0; i < iq.size(); ++i) {
        const double t = i / rate;
        const double carrier = t < 0.5 ? 0.5 : 0.06;
        iq[i] *= static_cast<float>(carrier + 0.25 * std::cos(kTwoPi * 1000 * t));
    }
    DemodParams p;
    p.mode = DemodMode::Am;
    p.squelchEnabled = false;
    Demodulator envelope(rate, p);
    const auto ordinary = demodulateChunks(envelope, iq);
    p.lockCarrier = true;
    Demodulator synchronous(rate, p);
    const auto locked = demodulateChunks(synchronous, iq);
    const std::size_t skip = 38400;
    REQUIRE(goertzelAmplitude(locked, 48000, 1000, skip) > 0.45);
    REQUIRE(goertzelAmplitude(locked, 48000, 2000, skip) < 0.02);
    REQUIRE(goertzelAmplitude(ordinary, 48000, 2000, skip) > 0.1);
    REQUIRE(goertzelAmplitude(locked, 48000, 80, skip) < 0.02);
}

TEST_CASE("AM anti-fading recovers a slow level loss with bounded gain", "[dsp][demod][am]") {
    constexpr double rate = 48000;
    AmSyncDemodulator plain, compensated;
    plain.configure(rate);
    compensated.configure(rate);
    std::vector<float> ordinary, corrected;
    for (std::size_t i = 0; i < 72000; ++i) {
        const double t = i / rate;
        const float amplitude = static_cast<float>((t < 0.5 ? 1.0 : 0.25)
            * (0.5 + 0.25 * std::cos(kTwoPi * 1000 * t)));
        const cf32 sample = amplitude * std::polar(1.0f, static_cast<float>(kTwoPi * 80 * t));
        ordinary.push_back(plain.process(sample, false, true));
        corrected.push_back(compensated.process(sample, true, true));
        REQUIRE(compensated.gain() >= 0.25);
        REQUIRE(compensated.gain() <= 4.0);
        REQUIRE(std::isfinite(corrected.back()));
    }
    const double before = goertzelAmplitude(ordinary, rate, 1000, 57600);
    const double after = goertzelAmplitude(corrected, rate, 1000, 57600);
    REQUIRE(after > before * 2.0);
    REQUIRE(after < before * 4.01);
}

TEST_CASE("Sticky AM lock holds carrier frequency through a short dropout and expires", "[dsp][demod][am]") {
    constexpr double rate = 48000;
    AmSyncDemodulator normal, sticky;
    normal.configure(rate);
    sticky.configure(rate);
    for (std::size_t i = 0; i < 24000; ++i) {
        const float t = static_cast<float>(i / rate);
        const auto sample = (0.5f + 0.1f * std::cos(static_cast<float>(kTwoPi * 1000) * t))
            * std::polar(1.0f, static_cast<float>(kTwoPi * 80) * t);
        normal.process(sample, false, false);
        sticky.process(sample, false, true);
    }
    REQUIRE(std::abs(sticky.frequencyHz() - 80.0) < 0.2);
    for (std::size_t i = 0; i < 4800; ++i) {
        normal.process({}, false, false);
        sticky.process({}, false, true);
    }
    REQUIRE(std::abs(normal.frequencyHz()) < 0.001);
    REQUIRE(std::abs(sticky.frequencyHz() - 80.0) < 0.2);
    for (std::size_t i = 0; i < 28800; ++i) sticky.process({}, false, true);
    REQUIRE(std::abs(sticky.frequencyHz()) < 0.001);
}

TEST_CASE("FIR kernels agree on unaligned windows and scalar tails", "[dsp][simd]") {
    if (!Fft::avx2Available()) SKIP("AVX2 unavailable; production uses the scalar kernels");
    std::mt19937 generator(91);
    std::uniform_real_distribution<float> random(-1.0f, 1.0f);
    std::vector<float> a(390), b(390), samples(390);
    std::vector<cf32> iq(390);
    for (std::size_t i = 0; i < a.size(); ++i) {
        a[i] = random(generator); b[i] = random(generator); samples[i] = random(generator);
        iq[i] = cf32(random(generator), random(generator));
    }
    for (const std::size_t length : {0u, 1u, 3u, 7u, 8u, 9u, 31u, 97u, 385u}) {
        CAPTURE(length);
        const float expected = detail::realDotScalar(a.data() + 1, samples.data() + 1, length);
        REQUIRE(std::abs(detail::realDotAvx2(a.data() + 1, samples.data() + 1, length) - expected) < 1.0e-5f);
        for (const float blend : {0.0f, 0.37f, 1.0f}) {
            const float interpolated = detail::blendedDotScalar(a.data() + 1, b.data() + 1, blend,
                                                              samples.data() + 1, length);
            REQUIRE(std::abs(detail::blendedDotAvx2(a.data() + 1, b.data() + 1, blend,
                samples.data() + 1, length) - interpolated) < 1.0e-5f);
        }
        const auto complexExpected = detail::complexDotScalar(a.data() + 1, iq.data() + 1, length);
        REQUIRE(std::abs(detail::complexDotAvx2(a.data() + 1, iq.data() + 1, length) - complexExpected) < 1.0e-5f);
    }
}

TEST_CASE("Complex FIR retains coefficient order for asymmetric filters", "[dsp][simd]") {
    ComplexDecimator filter({0.1f, 0.2f, 0.7f}, 1);
    std::vector<cf32> input(9), output;
    input[0] = cf32(1.0f, -0.5f);
    filter.process(input.data(), input.size(), output);
    REQUIRE(std::abs(output[0] - cf32(0.1f, -0.05f)) < 1.0e-7f);
    REQUIRE(std::abs(output[1] - cf32(0.2f, -0.1f)) < 1.0e-7f);
    REQUIRE(std::abs(output[2] - cf32(0.7f, -0.35f)) < 1.0e-7f);
    REQUIRE(output[3] == cf32{});
}

TEST_CASE("High-ratio resampling bounds coefficients and rejects multistage aliases", "[dsp][resampler]") {
    for (const double rate : {3200000.0, 20000000.0, 30720000.0}) {
        CAPTURE(rate);
        RationalResampler whole(rate, 48000.0), streamed(rate, 48000.0);
        REQUIRE(whole.decimationStages() >= 2);
        REQUIRE(whole.coefficientBytes() < 512 * 1024);
        const auto count = static_cast<std::size_t>(rate * 0.08);
        const double finalIntermediateRate = rate == 3200000.0 ? 100000.0
            : rate == 20000000.0 ? 20000000.0 / 192.0 : 96000.0;
        std::vector<float> input(count);
        for (std::size_t i = 0; i < count; ++i) {
            const double t = static_cast<double>(i) / rate;
            input[i] = static_cast<float>(std::sin(kTwoPi * 1000.0 * t)
                + 0.8 * std::sin(kTwoPi * 30000.0 * t)
                + 0.6 * std::sin(kTwoPi * (rate / 8.0 - 3000.0) * t)
                + 0.6 * std::sin(kTwoPi * (finalIntermediateRate - 5000.0) * t));
        }
        std::vector<float> reference, all, chunk;
        whole.process(input.data(), input.size(), reference);
        REQUIRE(reference.size() == 3840);
        REQUIRE(goertzelAmplitude(reference, 48000.0, 1000.0, 960) > 0.99);
        REQUIRE(goertzelAmplitude(reference, 48000.0, 1000.0, 960) < 1.01);
        REQUIRE(goertzelAmplitude(reference, 48000.0, 18000.0, 960) < 0.001);
        REQUIRE(goertzelAmplitude(reference, 48000.0, 3000.0, 960) < 0.001);
        REQUIRE(goertzelAmplitude(reference, 48000.0, 5000.0, 960) < 0.001);
        for (std::size_t position = 0; position < count;) {
            const std::size_t length = std::min(count - position, 1 + (position * 37) % 4096);
            streamed.process(input.data() + position, length, chunk);
            all.insert(all.end(), chunk.begin(), chunk.end());
            position += length;
            const auto expected = static_cast<std::size_t>(std::ceil(position * 48000.0 / rate - 1.0e-10));
            REQUIRE(all.size() == expected);
        }
        REQUIRE(all == reference);
        streamed.reset();
        streamed.process(input.data(), input.size(), chunk);
        REQUIRE(chunk == reference);
    }
}

TEST_CASE("Fractional phase interpolation preserves the upper audio passband", "[dsp][resampler]") {
    for (const double rate : {50000.0, 3200000.0, 30720000.0}) {
        CAPTURE(rate);
        std::vector<float> input(static_cast<std::size_t>(rate * 0.05));
        for (std::size_t i = 0; i < input.size(); ++i)
            input[i] = static_cast<float>(std::sin(kTwoPi * 18000.0 * i / rate));
        RationalResampler resampler(rate, 48000.0);
        std::vector<float> output;
        resampler.process(input.data(), input.size(), output);
        const double amplitude = goertzelAmplitude(output, 48000, 18000, 960);
        REQUIRE(amplitude > 0.99);
        REQUIRE(amplitude < 1.01);
    }
}

TEST_CASE("Resampler configuration benchmark", "[.][resampler-benchmark]") {
    using Clock = std::chrono::steady_clock;
    for (const double rate : {3200000.0, 20000000.0, 30720000.0}) {
        const auto start = Clock::now();
        RationalResampler resampler(rate, 48000.0);
        const double coldMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        const auto cachedStart = Clock::now();
        for (int repeat = 0; repeat < 100; ++repeat) {
            RationalResampler cached(rate, 48000.0);
            REQUIRE(cached.coefficientBytes() == resampler.coefficientBytes());
        }
        const double cachedMs = std::chrono::duration<double, std::milli>(Clock::now() - cachedStart).count() / 100.0;
        const auto oldTaps = std::clamp<std::size_t>(
            static_cast<std::size_t>(std::ceil(96.0 * rate / 48000.0)) | 1u, 97, 32767);
        std::vector<float> block(8192, 0.1f), output;
        const auto processStart = Clock::now();
        const auto samples = static_cast<std::size_t>(rate * 0.1);
        for (std::size_t offset = 0; offset < samples; offset += block.size())
            resampler.process(block.data(), std::min(block.size(), samples - offset), output);
        const double processMs = std::chrono::duration<double, std::milli>(Clock::now() - processStart).count();
        std::cout << "resampler rate=" << rate << " old_coefficient_bytes=" << (1025 * oldTaps * sizeof(float))
                  << " new_coefficient_bytes=" << resampler.coefficientBytes()
                  << " stages=" << resampler.decimationStages() << " cold_config_ms=" << coldMs
                  << " cached_config_ms=" << cachedMs << " process_100ms_ms=" << processMs
                  << " avx2=" << detail::firKernels().avx2 << '\n';
    }
}
