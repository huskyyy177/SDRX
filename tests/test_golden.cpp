#include "Deployment.h"
#include "core/SampleSource.h"
#include "dsp/SpectrumEngine.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <string>
#include <vector>

using namespace sdrx;

namespace {

std::vector<cf32> readDemo() {
    WavIqSource source(std::filesystem::path(SDRX_DEMO_WAV), false, false);
    REQUIRE(source.isOpen());

    std::vector<cf32> samples;
    samples.reserve(1200000);
    std::vector<cf32> buffer(8192);
    for (;;) {
        const std::ptrdiff_t count = source.read(buffer.data(), buffer.size());
        REQUIRE(count >= 0);
        if (count == 0) {
            break;
        }
        samples.insert(samples.end(), buffer.begin(), buffer.begin() + count);
    }
    return samples;
}

SpectrumFrame computeSpectrum(const std::vector<cf32>& samples) {
    SpectrumConfig config;
    config.fftSize = 4096;
    config.window = WindowType::BlackmanHarris;
    config.smoothing = 0.5f;

    SpectrumEngine engine(240000.0, config);
    SpectrumFrame last;
    engine.process(samples.data(), samples.size(), [&](SpectrumFrame&& frame) { last = std::move(frame); });
    REQUIRE(last.db.size() == 4096);
    return last;
}

} // namespace

TEST_CASE("Demo recording produces a stable spectrum", "[golden]") {
    const std::vector<cf32> samples = readDemo();
    REQUIRE(samples.size() == 1200000);

    const SpectrumFrame frame = computeSpectrum(samples);
    const std::size_t expectedPeak =
        2048 + static_cast<std::size_t>(std::llround(25000.0 / (240000.0 / 4096.0)));
    const long peakDelta = static_cast<long>(frame.peakBin) - static_cast<long>(expectedPeak);
    REQUIRE(std::abs(peakDelta) < 100); // NFM sidebands can be several kHz from the carrier
    REQUIRE(frame.peakDb > -19.0f);
    REQUIRE(frame.peakDb < -11.0f);

    const std::filesystem::path goldenPath =
        std::filesystem::path(SDRX_TEST_DATA_DIR) / "golden_demo_nfm_spectrum.csv";
    if (std::getenv("SDRX_UPDATE_GOLDEN") != nullptr) {
        std::ofstream output(goldenPath);
        REQUIRE(output.good());
        output << std::setprecision(8);
        for (float value : frame.db) {
            output << value << '\n';
        }
        WARN("golden spectrum written to " << goldenPath.string());
        return;
    }

    if (!std::filesystem::exists(goldenPath)) {
        BUNDLED_MISSING("golden spectrum missing; regenerate with SDRX_UPDATE_GOLDEN=1");
    }

    std::ifstream input(goldenPath);
    REQUIRE(input.good());
    std::vector<float> golden;
    float value = 0.0f;
    while (input >> value) {
        golden.push_back(value);
    }
    REQUIRE(golden.size() == frame.db.size());

    double worst = 0.0;
    for (std::size_t i = 0; i < golden.size(); ++i) {
        worst = std::max(worst, std::abs(static_cast<double>(golden[i] - frame.db[i])));
    }
    REQUIRE(worst < 0.2);
}
