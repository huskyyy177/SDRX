#include "dsp/RdsGroups.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

using namespace sdrx;

namespace {
// Parity contributions of the sixteen data bits, from low to high. A matrix
// encoder keeps the test transmitter independent of the decoder's long
// division implementation (NRSC-4-A Annex B generator polynomial).
constexpr std::array<std::uint16_t, 16> parity{
    0x1b9, 0x372, 0x35d, 0x303, 0x3bf, 0x2c7, 0x037, 0x06e,
    0x0dc, 0x1b8, 0x370, 0x359, 0x30b, 0x3af, 0x2e7, 0x077};
constexpr std::array<std::uint16_t, 4> offsets{0x0fc, 0x198, 0x168, 0x1b4};

std::uint32_t encode(std::uint16_t data, std::uint16_t offset) {
    auto check = offset;
    for (unsigned bit = 0; bit < 16; ++bit) {
        if (data & (1u << bit)) check ^= parity[bit];
    }
    return (static_cast<std::uint32_t>(data) << 10) | check;
}

std::vector<bool> group(std::uint16_t pi, std::uint16_t b, std::uint16_t c, std::uint16_t d) {
    const std::array<std::uint16_t, 4> words{pi, b, c, d};
    std::vector<bool> bits;
    for (unsigned word = 0; word < 4; ++word) {
        const auto offset = word == 2 && (b & 0x0800) != 0 ? 0x350u : offsets[word];
        const auto block = encode(words[word], static_cast<std::uint16_t>(offset));
        for (int bit = 25; bit >= 0; --bit) bits.push_back((block & (1u << bit)) != 0);
    }
    return bits;
}

void feed(RdsGroupDecoder& decoder, const std::vector<bool>& bits) {
    for (bool bit : bits) decoder.pushBit(bit);
}

std::uint16_t pair(char first, char second) {
    return static_cast<std::uint16_t>((static_cast<unsigned char>(first) << 8) |
                                      static_cast<unsigned char>(second));
}

void ps(RdsGroupDecoder& decoder, const std::string& name, unsigned passes = 2,
        std::uint16_t pi = 0x1234) {
    REQUIRE(name.size() == 8);
    for (unsigned pass = 0; pass < passes; ++pass) {
        for (unsigned segment = 0; segment < 4; ++segment) {
            feed(decoder, group(pi, static_cast<std::uint16_t>(0x06a0u | segment), 0,
                                pair(name[segment * 2], name[segment * 2 + 1])));
        }
    }
}
}

TEST_CASE("RDS group sync requires all four correct checkwords", "[dsp][rds]") {
    // Published examples in NRSC-4-A Annex B.1.1, pages 74 and 75.
    REQUIRE(encode(0x0001, 0x198) == 0x421u);
    REQUIRE(encode(0xffff, 0x198) == 0x3fffd55u);
    // Fixed values also pin the bit order and offset-word convention.
    REQUIRE(encode(0x1234, 0x0fc) == 0x48d06au);
    REQUIRE(encode(0x06a0, 0x198) == 0x1a81f9u);
    REQUIRE(encode(0x0000, 0x168) == 0x168u);
    REQUIRE(encode(0x5344, 0x1b4) == 0x14d1256u);
    RdsGroupDecoder decoder;
    for (bool bit : {true, false, true, true, false, false, true}) decoder.pushBit(bit);
    const auto bits = group(0x1234, 0x06a0, 0, pair('S', 'D'));
    for (std::size_t i = 0; i < bits.size() - 1; ++i) decoder.pushBit(bits[i]);
    REQUIRE_FALSE(decoder.status().synced);
    decoder.pushBit(bits.back());
    const auto status = decoder.status();
    REQUIRE(status.synced);
    REQUIRE(status.pi == 0x1234);
    REQUIRE(status.pty == 21);
    REQUIRE(status.tp);
    REQUIRE(status.goodGroups == 1);
    REQUIRE(status.programService.empty());
}

TEST_CASE("RDS PS is published only as a repeated complete name", "[dsp][rds]") {
    RdsGroupDecoder decoder;
    ps(decoder, "SDRX FM ", 1);
    REQUIRE(decoder.status().programService.empty());
    ps(decoder, "SDRX FM ", 1);
    REQUIRE(decoder.status().programService == "SDRX FM");
    // Partial data from a new name must leave the published name intact.
    feed(decoder, group(0x1234, 0x06a0, 0, pair('N', 'E')));
    feed(decoder, group(0x1234, 0x06a0, 0, pair('N', 'E')));
    REQUIRE(decoder.status().programService == "SDRX FM");
    ps(decoder, "NEWS FM ", 2);
    REQUIRE(decoder.status().programService == "NEWS FM");
}

TEST_CASE("RDS bad blocks cannot publish station metadata", "[dsp][rds]") {
    RdsGroupDecoder decoder;
    ps(decoder, "SDRX FM ");
    const auto groupsBefore = decoder.status().goodGroups;
    auto corrupt = group(0xbeef, 0x0000, 0, pair('X', 'X'));
    corrupt[58] = !corrupt[58];
    feed(decoder, corrupt);
    REQUIRE(decoder.status().pi == 0x1234);
    REQUIRE(decoder.status().programService == "SDRX FM");
    REQUIRE(decoder.status().goodGroups == groupsBefore);
    REQUIRE(decoder.status().badBlocks >= 1);
    ps(decoder, "RADIO B ", 2, 0xbeef);
    REQUIRE(decoder.status().pi == 0xbeef);
    REQUIRE(decoder.status().programService == "RADIO B");
}

TEST_CASE("RDS rejects every single bit error in a complete group", "[dsp][rds]") {
    for (unsigned errorBit = 0; errorBit < 104; ++errorBit) {
        RdsGroupDecoder decoder;
        feed(decoder, group(0x1234, 0x0000, 0, pair('A', 'B')));
        auto corrupt = group(0xbeef, 0x0c00, 0xbeef, pair('X', 'X'));
        corrupt[errorBit] = !corrupt[errorBit];
        feed(decoder, corrupt);
        CAPTURE(errorBit);
        REQUIRE(decoder.status().goodGroups == 1);
        REQUIRE(decoder.status().pi == 0x1234);
        // A subsequent complete group can reestablish block boundaries.
        for (unsigned repeat = 0; repeat < 3; ++repeat) {
            feed(decoder, group(0xbeef, 0x0c00, 0xbeef, pair('X', 'X')));
        }
        REQUIRE(decoder.status().pi == 0xbeef);
    }
}

TEST_CASE("RDS keeps block cadence through arbitrary payload contents", "[dsp][rds]") {
    RdsGroupDecoder decoder;
    std::uint32_t random = 0x68f9412au;
    const auto next = [&random] {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return static_cast<std::uint16_t>(random);
    };
    for (unsigned i = 0; i < 512; ++i) {
        const auto a = next();
        const auto b = next();
        const auto c = (b & 0x0800) != 0 ? a : next();
        const auto d = next();
        feed(decoder, group(a, b, c, d));
        REQUIRE(decoder.status().goodGroups == i + 1);
        REQUIRE(decoder.status().pi == a);
    }
}

TEST_CASE("RDS version B requires C prime and matching repeated PI", "[dsp][rds]") {
    RdsGroupDecoder decoder;
    feed(decoder, group(0x1234, 0x0800, 0x1234, pair('A', 'B')));
    REQUIRE(decoder.status().synced);
    REQUIRE(decoder.status().goodGroups == 1);
    feed(decoder, group(0x1234, 0x0800, 0x9999, pair('C', 'D')));
    REQUIRE(decoder.status().goodGroups == 1);
    auto incorrectOffset = group(0x1234, 0x0800, 0x1234, pair('E', 'F'));
    const auto wrongC = encode(0x1234, offsets[2]);
    for (unsigned bit = 0; bit < 26; ++bit) incorrectOffset[52 + bit] = ((wrongC >> (25 - bit)) & 1u) != 0;
    feed(decoder, incorrectOffset);
    REQUIRE(decoder.status().goodGroups == 1);
    feed(decoder, group(0x1234, 0x0800, 0x1234, pair('E', 'F')));
    REQUIRE(decoder.status().goodGroups == 2);
}

TEST_CASE("RDS RadioText handles out of order segments and A B changes", "[dsp][rds]") {
    RdsGroupDecoder decoder;
    feed(decoder, group(0x1234, 0x2001, pair('O', ' '), pair('F', 'M')));
    feed(decoder, group(0x1234, 0x2002, pair('\r', ' '), pair(' ', ' ')));
    REQUIRE(decoder.status().radioText.empty());
    feed(decoder, group(0x1234, 0x2000, pair('H', 'E'), pair('L', 'L')));
    REQUIRE(decoder.status().radioText == "HELLO FM");
    // Toggling A/B invalidates the old text even before the first segment.
    feed(decoder, group(0x1234, 0x2011, pair('E', '\r'), pair(' ', ' ')));
    REQUIRE(decoder.status().radioText.empty());
    feed(decoder, group(0x1234, 0x2010, pair('T', 'U'), pair('N', 'E')));
    REQUIRE(decoder.status().radioText == "TUNEE");
    // Group 2B has two characters per segment and C' carries the PI.
    feed(decoder, group(0x1234, 0x2810, 0x1234, pair('O', 'K')));
    REQUIRE(decoder.status().radioText.empty());
    feed(decoder, group(0x1234, 0x2811, 0x1234, pair('\r', ' ')));
    REQUIRE(decoder.status().radioText == "OK");
}

TEST_CASE("RDS RadioText clears changed messages even without a flag toggle", "[dsp][rds]") {
    RdsGroupDecoder decoder;
    feed(decoder, group(0x1234, 0x2000, pair('O', 'L'), pair('D', ' ')));
    feed(decoder, group(0x1234, 0x2001, pair('T', 'X'), pair('T', '\r')));
    REQUIRE(decoder.status().radioText == "OLD TXT");
    feed(decoder, group(0x1234, 0x2000, pair('N', 'E'), pair('W', ' ')));
    REQUIRE(decoder.status().radioText.empty());
    feed(decoder, group(0x1234, 0x2001, pair('N', 'O'), pair('W', '\r')));
    REQUIRE(decoder.status().radioText == "NEW NOW");
}

TEST_CASE("RDS labels use the G0 character repertoire without control text", "[dsp][rds]") {
    RdsGroupDecoder decoder;
    ps(decoder, std::string{'C', 'a', 'f', static_cast<char>(0x82), ' ', '$', '^', ' '});
    REQUIRE(decoder.status().programService == "Café ¤―");
    feed(decoder, group(0x1234, 0x2000, pair('A', '\n'), pair('B', '\r')));
    REQUIRE(decoder.status().radioText == "A B");
}

TEST_CASE("RDS reacquires after a bit slip and clears stale labels on loss", "[dsp][rds]") {
    RdsGroupDecoder decoder;
    ps(decoder, "SDRX FM ");
    auto slipped = group(0x1234, 0x0000, 0, pair('S', 'D'));
    slipped.erase(slipped.begin() + 32);
    feed(decoder, slipped);
    const auto before = decoder.status().goodGroups;
    ps(decoder, "SDRX FM ", 2);
    REQUIRE(decoder.status().goodGroups >= before + 7);
    REQUIRE(decoder.status().programService == "SDRX FM");
    for (unsigned i = 0; i < 2000; ++i) decoder.pushBit(false);
    REQUIRE_FALSE(decoder.status().synced);
    REQUIRE(decoder.status().pi == 0);
    REQUIRE(decoder.status().programService.empty());
    REQUIRE(decoder.status().radioText.empty());
    ps(decoder, "SDRX FM ");
    REQUIRE(decoder.status().synced);
    REQUIRE(decoder.status().programService == "SDRX FM");
    decoder.reset();
    REQUIRE_FALSE(decoder.status().synced);
    REQUIRE(decoder.status().goodGroups == 0);
    REQUIRE(decoder.status().badBlocks == 0);
}
