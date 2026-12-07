#include "dsp/RdsDecoder.h"
#include "dsp/Demodulator.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <string>
#include <vector>

using namespace sdrx;

namespace {
// Independent test transmitter. Bits are serialized MSB first and checkwords
// are the polynomial remainder XOR the standard block offset. The waveform
// uses differential coding, opposite impulse pairs and the transmit half of
// the prescribed 100% cosine roll-off, before 57 kHz DSB-SC modulation.
std::uint32_t encodeRdsBlock(std::uint16_t payload, std::uint16_t offset) {
    std::uint32_t remainder = static_cast<std::uint32_t>(payload) << 10;
    for (int bit = 25; bit >= 10; --bit) {
        if (remainder & (1u << bit)) remainder ^= 0x5b9u << (bit - 10);
    }
    return (static_cast<std::uint32_t>(payload) << 10) | ((remainder ^ offset) & 0x3ffu);
}

void appendRdsGroup(std::vector<bool>& bits, std::uint16_t a, std::uint16_t b,
                    std::uint16_t c, std::uint16_t d) {
    const std::uint16_t payloads[]{a, b, c, d};
    const std::uint16_t offsets[]{0xfc, 0x198, 0x168, 0x1b4};
    for (int block = 0; block < 4; ++block) {
        const auto encoded = encodeRdsBlock(payloads[block], offsets[block]);
        for (int bit = 25; bit >= 0; --bit) bits.push_back((encoded >> bit) & 1u);
    }
}

std::vector<bool> stationBits(unsigned repetitions = 8) {
    std::vector<bool> result;
    const std::string ps = "SDRX FM ";
    const std::string rt = "RDS multiplex verified\r  ";
    for (unsigned repetition = 0; repetition < repetitions; ++repetition) {
        for (unsigned segment = 0; segment < 4; ++segment) {
            appendRdsGroup(result, 0x52ab, static_cast<std::uint16_t>(0x400u | (8u << 5) | segment),
                           0xe0e0, static_cast<std::uint16_t>((ps[segment * 2] << 8) | ps[segment * 2 + 1]));
        }
        for (unsigned segment = 0; segment < 6; ++segment) {
            const auto i = segment * 4;
            appendRdsGroup(result, 0x52ab, static_cast<std::uint16_t>(0x2400u | (8u << 5) | segment),
                static_cast<std::uint16_t>((rt[i] << 8) | rt[i + 1]),
                static_cast<std::uint16_t>((rt[i + 2] << 8) | rt[i + 3]));
        }
    }
    return result;
}

std::vector<float> rdsMultiplex(double rate, double phase = 0.0, double clockPpm = 0.0,
                                bool withData = true, unsigned repetitions = 8) {
    const auto bits = stationBits(repetitions);
    constexpr std::size_t shapingLength = 129;
    constexpr std::size_t chipSamples = 8;
    std::vector<float> shaping(shapingLength);
    for (std::size_t i = 0; i < shaping.size(); ++i) {
        const double t = (static_cast<double>(i) - 64.0) / chipSamples;
        shaping[i] = static_cast<float>(std::abs(std::abs(t) - .25) < 1.0e-9
            ? 1.0 : 4.0 * std::cos(2.0 * std::numbers::pi * t) /
                      (std::numbers::pi * (1.0 - 16.0 * t * t)));
    }
    std::vector<float> shaped(bits.size() * 16 + shapingLength + 16, 0.0f);
    bool differential = false;
    for (std::size_t i = 0; i < bits.size(); ++i) {
        differential = differential != bits[i];
        const float sign = differential ? 1.0f : -1.0f;
        for (std::size_t tap = 0; tap < shaping.size(); ++tap) {
            shaped[i * 16 + tap] += sign * shaping[tap];
            shaped[i * 16 + chipSamples + tap] -= sign * shaping[tap];
        }
    }
    const double clock = 1.0 + clockPpm * 1e-6;
    const auto length = static_cast<std::size_t>(rate * (shaped.size() - 2) / (19000.0 * clock));
    std::vector<float> result(length);
    std::mt19937 random(93241);
    std::normal_distribution<float> noise(0.0f, 0.0005f);
    for (std::size_t i = 0; i < result.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        const double chipPosition = t * 19000.0 * clock;
        const auto index = static_cast<std::size_t>(chipPosition);
        const double fraction = chipPosition - index;
        const double baseband = shaped[index] * (1.0 - fraction) + shaped[index + 1] * fraction;
        const double carrier = std::cos(2.0 * std::numbers::pi * (57000.0 * clock) * t + phase);
        const double pilot = 0.09 * std::cos(2.0 * std::numbers::pi * (19000.0 * clock) * t);
        const double mono = 0.25 * std::sin(2.0 * std::numbers::pi * 1000.0 * t);
        const double stereo = 0.15 * std::sin(2.0 * std::numbers::pi * 14000.0 * t) *
                              std::cos(2.0 * std::numbers::pi * (38000.0 * clock) * t);
        result[i] = static_cast<float>(pilot + mono + stereo + (withData ? .035 * baseband * carrier : 0.0))
                    + noise(random);
    }
    return result;
}

RdsSnapshot receiveMultiplex(const std::vector<float>& multiplex, double rate, std::size_t chunk) {
    RdsDecoder receiver(rate);
    for (std::size_t offset = 0; offset < multiplex.size(); offset += chunk)
        receiver.process(multiplex.data() + offset, std::min(chunk, multiplex.size() - offset));
    return receiver.snapshot();
}
}

TEST_CASE("RDS decodes station and radio text from a shaped stereo FM multiplex", "[dsp][rds]") {
    const auto multiplex = rdsMultiplex(240000.0, 1.17);
    const auto status = receiveMultiplex(multiplex, 240000.0, 4096);
    REQUIRE(status.synced);
    REQUIRE(status.pi == 0x52ab);
    REQUIRE(status.pty == 8);
    REQUIRE(status.tp);
    REQUIRE(status.programService == "SDRX FM");
    REQUIRE(status.radioText == "RDS multiplex verified");
    REQUIRE(status.goodGroups >= 20);
}

TEST_CASE("RDS accepts quadrature subcarrier phase and specified clock tolerance", "[dsp][rds]") {
    const auto multiplex = rdsMultiplex(192000.0, std::numbers::pi / 2.0, 100.0, true, 12);
    const auto status = receiveMultiplex(multiplex, 192000.0, 1763);
    REQUIRE(status.synced);
    REQUIRE(status.pi == 0x52ab);
    REQUIRE(status.programService == "SDRX FM");
    REQUIRE(status.radioText == "RDS multiplex verified");
}

TEST_CASE("RDS state is independent of input block boundaries", "[dsp][rds]") {
    const auto multiplex = rdsMultiplex(240000.0, -2.2, -80.0, true, 4);
    const auto small = receiveMultiplex(multiplex, 240000.0, 97);
    const auto large = receiveMultiplex(multiplex, 240000.0, 32768);
    REQUIRE(small.synced);
    REQUIRE(large.synced);
    REQUIRE(small.pi == large.pi);
    REQUIRE(small.programService == "SDRX FM");
    REQUIRE(large.programService == small.programService);
    REQUIRE(small.radioText == "RDS multiplex verified");
    REQUIRE(large.radioText == small.radioText);
}

TEST_CASE("RDS clears stale station data on reset and signal loss", "[dsp][rds]") {
    const auto multiplex = rdsMultiplex(240000.0, 0.0, 0.0, true, 4);
    RdsDecoder receiver(240000.0);
    receiver.process(multiplex.data(), multiplex.size());
    REQUIRE(receiver.snapshot().synced);
    receiver.reset();
    REQUIRE_FALSE(receiver.snapshot().synced);
    REQUIRE(receiver.snapshot().programService.empty());
    REQUIRE(receiver.snapshot().radioText.empty());
    receiver.process(multiplex.data(), multiplex.size());
    REQUIRE(receiver.snapshot().synced);
    std::vector<float> silence(480000, 0.0f);
    receiver.process(silence.data(), silence.size());
    REQUIRE_FALSE(receiver.snapshot().synced);
    REQUIRE(receiver.snapshot().programService.empty());
}

TEST_CASE("RDS does not label an ordinary stereo multiplex or undersampled stream", "[dsp][rds]") {
    const auto multiplex = rdsMultiplex(240000.0, 0.0, 0.0, false, 4);
    const auto status = receiveMultiplex(multiplex, 240000.0, 4096);
    REQUIRE_FALSE(status.synced);
    REQUIRE(status.pi == 0);
    REQUIRE(status.programService.empty());
    REQUIRE(status.radioText.empty());
    RdsDecoder undersampled(96000.0);
    REQUIRE_FALSE(undersampled.supported());
    undersampled.process(multiplex.data(), multiplex.size());
    REQUIRE_FALSE(undersampled.snapshot().synced);
    REQUIRE_THROWS_AS(RdsDecoder(std::numeric_limits<double>::quiet_NaN()), std::invalid_argument);
    REQUIRE_THROWS_AS(RdsDecoder(0.0), std::invalid_argument);
}

TEST_CASE("WFM receiver decodes RDS before audio filtering and clears it when retuned", "[dsp][rds][demod]") {
    constexpr double rate = 240000.0;
    const auto multiplex = rdsMultiplex(rate, 0.71, 0.0, true, 4);
    std::vector<cf32> iq(multiplex.size());
    double phase = 0.0;
    for (std::size_t i = 0; i < multiplex.size(); ++i) {
        phase += 2.0 * std::numbers::pi * 75000.0 * multiplex[i] / rate;
        iq[i] = cf32(static_cast<float>(.5 * std::cos(phase)), static_cast<float>(.5 * std::sin(phase)));
    }
    DemodParams params;
    params.mode = DemodMode::Wfm;
    params.bandwidthHz = 180000.0;
    params.offsetHz = 0.0;
    params.squelchDb = -140.0;
    params.deemphasis = true;
    params.rdsEnabled = true;
    Demodulator demodulator(rate, params);
    std::vector<float> audio;
    for (std::size_t offset = 0; offset < iq.size(); offset += 4096)
        demodulator.processStereo(iq.data() + offset, std::min<std::size_t>(4096, iq.size() - offset), audio);
    const auto status = demodulator.rdsStatus();
    REQUIRE(status.synced);
    REQUIRE(status.pi == 0x52ab);
    REQUIRE(status.programService == "SDRX FM");
    REQUIRE(status.radioText == "RDS multiplex verified");
    params.offsetHz = 1000.0;
    demodulator.setParams(params);
    demodulator.processStereo(iq.data(), 1024, audio);
    REQUIRE_FALSE(demodulator.rdsStatus().synced);
    REQUIRE(demodulator.rdsStatus().programService.empty());
    REQUIRE(demodulator.rdsStatus().radioText.empty());
}
