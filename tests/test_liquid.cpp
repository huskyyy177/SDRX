#include "dsp/LiquidDsp.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

using namespace sdrx;

TEST_CASE("FM backend recovers normalized deviation across stream boundaries", "[dsp][liquid]") {
    if (std::getenv("SDRX_REQUIRE_LIQUID")) REQUIRE(FmDiscriminator::liquidAvailable());
    for (const double deviation : {3000.0, 75000.0}) {
        CAPTURE(deviation, FmDiscriminator::liquidVersion());
        constexpr double rate = 240000.0;
        std::vector<cf32> input(48000);
        double phase = 0.0;
        for (std::size_t i = 0; i < input.size(); ++i) {
            phase += kTwoPi * deviation * 0.6 * std::sin(kTwoPi * 1000.0 * i / rate) / rate;
            input[i] = cf32(static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase)));
        }
        std::vector<float> native(input.size()), selected(input.size()), whole(input.size());
        FmDiscriminator reference(rate, deviation, false), backend(rate, deviation), contiguous(rate, deviation);
        REQUIRE(backend.usingLiquid() == FmDiscriminator::liquidAvailable());
        reference.process(input.data(), input.size(), native.data());
        contiguous.process(input.data(), input.size(), whole.data());
        for (std::size_t offset = 0; offset < input.size(); offset += 137) {
            const auto count = std::min<std::size_t>(137, input.size() - offset);
            backend.process(input.data() + offset, count, selected.data() + offset);
        }
        REQUIRE(selected == whole);
        double maxError = 0.0;
        double toneError = 0.0;
        for (std::size_t i = 1; i < input.size(); ++i) {
            maxError = std::max(maxError, std::abs(static_cast<double>(selected[i] - native[i])));
            toneError = std::max(toneError, std::abs(selected[i] - 0.6 * std::sin(kTwoPi * 1000.0 * i / rate)));
        }
        REQUIRE(maxError < 0.00001);
        REQUIRE(toneError < 0.00001);
        backend.reset();
        backend.process(input.data(), input.size(), selected.data());
        REQUIRE(selected == whole);
    }
}
