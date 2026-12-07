#include "plugin/PluginManager.h"

#include <catch2/catch_test_macros.hpp>
#include <QTemporaryDir>

#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

using namespace sdrx;

TEST_CASE("Demo plugin loads through the versioned C ABI", "[plugin]") {
    const std::filesystem::path pluginPath = SDRX_DEMO_PLUGIN;
    REQUIRE(std::filesystem::exists(pluginPath));

    PluginManager manager;
    const std::size_t loaded = manager.scan(pluginPath.parent_path());
    REQUIRE(loaded >= 1);
    REQUIRE(manager.processorCount() >= 1);
    REQUIRE(manager.summary().find("Demo Plugin") != std::string::npos);

    std::vector<float> block(4800, 0.0005f);
    manager.processAudio(block.data(), block.size());

    bool changed = false;
    for (float value : block) {
        REQUIRE(std::isfinite(value));
        if (std::abs(value - 0.0005f) > 1.0e-5f) changed = true;
    }
    REQUIRE(changed);

    manager.reset();
}

TEST_CASE("Built-in AGC skips only the bundled demo processor and resumes it with fresh gain", "[plugin]") {
    QTemporaryDir directory;
    REQUIRE(directory.isValid());
    const std::filesystem::path dir(directory.path().toStdWString());
    std::filesystem::copy_file(SDRX_DEMO_PLUGIN, dir / "a_demo.dll");
    std::filesystem::copy_file(SDRX_TEST_GAIN_PLUGIN, dir / "b_test.dll");
    PluginManager manager;
    REQUIRE(manager.scan(dir) == 2);

    const std::vector<float> input(2048, 0.001f);
    auto withDemo = input;
    REQUIRE(manager.processAudio(withDemo.data(), withDemo.size()));
    auto builtin = input;
    REQUIRE(manager.processAudio(builtin.data(), builtin.size(), true));
    REQUIRE(builtin == std::vector<float>(input.size(), 0.0005f));
    REQUIRE(withDemo != builtin);
    auto resumed = input;
    REQUIRE(manager.processAudio(resumed.data(), resumed.size()));
    REQUIRE(resumed == withDemo);
}

TEST_CASE("CW channel plugin decodes independently on concurrent VFOs and resets one instance", "[plugin][morse]") {
    PluginManager manager;
    REQUIRE(manager.scan(std::filesystem::path(SDRX_DEMO_PLUGIN).parent_path()) >= 1);
    auto key = [&](unsigned id, bool on, int units, const char* mode = "CW") {
        // Split across blocks that do not align with the decoder's 4 ms envelope windows.
        std::vector<float> iq(2 * 127);
        for (int k = 0; k < 127; ++k) iq[2*k] = on ? .6f : 0.f;
        for (int n = units * 3600; n > 0; n -= 127) {
            const sdrx_channel_block block{sizeof(sdrx_channel_block), id, mode, 48000., 1e8, 500., iq.data(), static_cast<unsigned>(std::min(n,127))};
            manager.processChannel(block);
        }
    };
    auto letter = [&](unsigned id, const std::string& code) {
        for (const char ch : code) { key(id, true, ch == '-' ? 3 : 1); key(id, false, 1); }
        key(id, false, 2);
    };
    letter(2, "..."); letter(0, "."); letter(2, "---"); letter(2, "...");
    REQUIRE(manager.decoderText(2).find("SOS") != std::string::npos);
    REQUIRE(manager.decoderText(0).find("E") != std::string::npos);
    key(1, true, 1, "NFM"); key(1, false, 4, "NFM");
    REQUIRE(manager.decoderText(1).empty());
    manager.resetChannel(2);
    REQUIRE(manager.decoderText(2).empty());
    REQUIRE_FALSE(manager.decoderText(0).empty());
}
