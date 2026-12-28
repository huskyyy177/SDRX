#include "radio/NativeChannel.h"
#include "DscTestWords.h"
#include <catch2/catch_test_macros.hpp>
#include <array>

using namespace sdrx;
using namespace sdrx::radio;
TEST_CASE("DSC reads narrow direct FSK and VHF audio FSK from the same time-diverse call", "[workbench][dsc]") {
    for (bool vhf : {false,true}) {
        CAPTURE(vhf);
        auto words = test::dscCall;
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
    auto corrupt = test::dscCall;
    corrupt[56] = corrupt[61] = 0x07b; // check symbol passes its own parity but fails packet ECC
    DscFramer rx;
    bool accepted = false;
    for (auto word : corrupt) for (int bit=9; bit>=0; --bit) accepted |= rx.bit((word>>bit)&1).has_value();
    CHECK_FALSE(accepted);
}
