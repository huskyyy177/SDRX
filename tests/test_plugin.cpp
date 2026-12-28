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

#ifdef _WIN32
#include <chrono>
#include <thread>
TEST_CASE("Isolated effects bypass stalls and crashes without damaging a second processor","[plugin][isolation]") {
    using namespace std::chrono_literals;
    QTemporaryDir temp;REQUIRE(temp.isValid());
    const std::filesystem::path dir(temp.path().toStdWString());
    std::filesystem::copy_file(SDRX_TEST_SLOW_PLUGIN,dir/"a_slow.dll");
    std::filesystem::copy_file(SDRX_TEST_GAIN_PLUGIN,dir/"b_healthy.dll");
    for (int command:{3,20,150,800,-1,-2,-3,-4}) {
        CAPTURE(command);
        PluginManager manager;
        REQUIRE(manager.scanIsolated(dir)==2);
        REQUIRE(manager.health().size()==3);
        std::vector<float> data(480,1.f);
        data.front()=float(command);
        const auto start=std::chrono::steady_clock::now();
        CHECK(manager.processAudio(data.data(),data.size()));
        const auto elapsed=std::chrono::steady_clock::now()-start;
        const auto waitMs=std::chrono::duration<double,std::milli>(elapsed).count();
        INFO("wait ms "<<waitMs);
        CHECK(elapsed<20ms);
        CHECK(data.back()==.5f);
        auto status=manager.health().front();
        REQUIRE(status.bypassed>0);
        if (command>0 || command==-4) {
            CHECK(status.timeouts==1);
            CHECK(status.peakMs>0);
        }
        if (command==800) {
            std::this_thread::sleep_for(280ms);
            data.assign(480,1.f);manager.processAudio(data.data(),data.size());
            CHECK_FALSE(manager.health().front().alive);CHECK(data.back()==.5f);
        } else if (command>0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(70+command));
            data.assign(480,1.f);
            REQUIRE(manager.processAudio(data.data(),data.size()));
            CHECK(data.front()==.5f);CHECK(data[120]>.125f);CHECK(data[120]<.5f);CHECK(data.back()==.125f);
        } else {
            // Shutdown and the delayed non-finite reply can both finish
            // after the 1 ms audio deadline, without another audio call.
            const auto deadline=std::chrono::steady_clock::now()+500ms;
            while (manager.health().front().alive && std::chrono::steady_clock::now()<deadline)
                std::this_thread::sleep_for(1ms);
            CHECK_FALSE(manager.health().front().alive);
            data.assign(480,1.f);REQUIRE(manager.processAudio(data.data(),data.size()));
            CHECK(data.back()==.5f);
        }
    }
}

TEST_CASE("An isolated observer has bounded backlog and cannot publish a pre-reset reply","[plugin][isolation]") {
    using namespace std::chrono_literals;
    PluginManager manager;
    REQUIRE(manager.scanIsolated(SDRX_TEST_SLOW_PLUGIN)==1);
    std::array<float,960> iq{};
    sdrx_channel_block view{sizeof(view),3,"AM",48000,100000000,10000,iq.data(),480};
    const auto start=std::chrono::steady_clock::now();
    for(int i=0;i<160;++i) manager.processChannel(view);
    CHECK(std::chrono::steady_clock::now()-start<100ms);
    CHECK(manager.health().back().dropped>0);
    manager.resetChannel(3);view.tuned_hz=200000000;
    manager.processChannel(view);
    auto end=std::chrono::steady_clock::now()+1s;
    while (manager.decoderText(3).empty() && std::chrono::steady_clock::now()<end)
        std::this_thread::sleep_for(1ms);
    CHECK(manager.decoderText(3)=="VFO3 200000000");
    CHECK(manager.decoderText(0).empty());
}
#endif

#ifdef _WIN32
TEST_CASE("Plugin inventory detects wrong architecture, absent entry points and disabled workers","[plugin][isolation]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const std::filesystem::path dir(tmp.path().toStdWString());
    std::filesystem::copy_file(SDRX_TEST_GAIN_PLUGIN,dir/"ok.dll");
    std::filesystem::copy_file(SDRX_TEST_SLOW_PLUGIN,dir/"off.DLL");
    std::filesystem::copy_file(SDRX_TEST_DECODER,dir/"foreign.dll");
    PluginManager host;
    REQUIRE(host.scanIsolated(dir,{"OFF.dll"})==1);
    const auto& entries=host.inventory();
    REQUIRE(entries.size()==3);
    CHECK(entries[0].state=="architecture");
    CHECK(entries[1].state=="disabled");
    CHECK_FALSE(entries[1].enabled);
    CHECK(entries[2].state=="ready");
    CHECK(entries[2].capabilities==SDRX_CAP_AUDIO_PROCESSOR);
}
#endif
