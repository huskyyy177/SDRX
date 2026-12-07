#include "radio/NativeChannel.h"
#include <catch2/catch_test_macros.hpp>
#include <array>

using namespace sdrx;
using namespace sdrx::radio;
namespace {
// Fixed on-wire words for an ordinary individual call, including delayed copies and ECC.
// ITU-R M.493 symbol table and time-diversity order, MSB here means first bit received.
constexpr std::array<unsigned,62> call{
    0x2f9,0x3d9,0x2f9,0x1da,0x2f9,0x2da,0x2f9,0x0db,0x2f9,0x35a,0x2f9,0x15b,0x07b,0x25b,0x07b,0x05c,
    0x007,0x07b,0x0c5,0x07b,0x115,0x007,0x074,0x0c5,0x007,0x115,0x09c,0x074,0x007,0x007,0x11c,0x09c,
    0x0cc,0x007,0x1b3,0x11c,0x007,0x0cc,0x1ba,0x1b3,0x1f9,0x007,0x1f9,0x1ba,0x1f9,0x1f9,0x1f9,0x1f9,
    0x1f9,0x1f9,0x1f9,0x1f9,0x1f9,0x1f9,0x2ba,0x1f9,0x3d9,0x1f9,0x2ba,0x2ba,0x2ba,0x3d9
};
}
TEST_CASE("DSC reads narrow direct FSK and VHF audio FSK from the same time-diverse call", "[workbench][dsc]") {
    for (bool vhf : {false,true}) {
        CAPTURE(vhf);
        auto words = call;
        words[22] ^= 1; // erase a direct symbol, its repeat is intact
        NativeChannel rx(vhf ? RxKind::DscVhf : RxKind::DscHf);
        constexpr double rate = 48000;
        std::array<cf32,137> block;
        unsigned used = 0;
        double audio = 0, phase = .9;
        auto sampleBit = [&](bool one) {
            const double tone = one ? 2100 : 1300;
            for (int n=0; n<(vhf ? 40 : 480); ++n) {
                audio = std::remainder(audio+kTwoPi*tone/rate, kTwoPi);
                const double hz = vhf ? 2900*std::cos(audio) : one ? -85 : 85;
                phase = std::remainder(phase+kTwoPi*hz/rate, kTwoPi);
                block[used++] = std::polar(.8f, float(phase));
                if (used==block.size()) { rx.feed(block, rate, 10e6, vhf ? 16000 : 1000); used=0; }
            }
        };
        for (int i=0; i<48; ++i) sampleBit(i%2);
        for (auto word : words) for (int bit=9; bit>=0; --bit) sampleBit((word>>bit)&1);
        for (int i=0; i<20; ++i) sampleBit(i%2);
        const auto result = rx.reading();
        REQUIRE(result.frames==1);
        CHECK(result.text.find("009876540")!=result.text.npos);
        CHECK(result.text.find("001234560")!=result.text.npos);
    }
    auto corrupt = call;
    corrupt[56] = corrupt[61] = 0x07b; // check symbol passes its own parity but fails packet ECC
    DscFramer rx;
    bool accepted = false;
    for (auto word : corrupt) for (int bit=9; bit>=0; --bit) accepted |= rx.bit((word>>bit)&1).has_value();
    CHECK_FALSE(accepted);
}
