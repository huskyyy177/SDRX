#include "Deployment.h"
#include "audio/VstEffect.h"
#include <catch2/catch_test_macros.hpp>
#include <QTemporaryDir>
#include <cstdlib>
#include <fstream>
#include <vector>
using namespace sdrx;

TEST_CASE("VST3 loading rejects a file without a plugin factory", "[workbench][vst]") {
    QTemporaryDir dir;
    auto file=std::filesystem::path(dir.filePath("empty.vst3").toStdWString());
    std::ofstream(file).put('x');
    QString error;
    CHECK_FALSE(VstEffect::load(file,error));
    CHECK_FALSE(error.isEmpty());
}
TEST_CASE("Steinberg ADelay processes stereo impulses and applies parameter automation", "[workbench][vst]") {
    const char* fixture=std::getenv("SDRX_VST_ADELAY");
    if (!fixture) FIXTURE_MISSING("Set SDRX_VST_ADELAY to Steinberg's ADelay.vst3 bundle");
    QString error;
    auto effect=VstEffect::load(std::filesystem::path(fixture),error);
    INFO(error.toStdString());
    REQUIRE(effect);
    const auto params=effect->parameters();
    int delay=-1, bypass=-1;
    for (int i=0;i<params.size();++i) {
        const auto label=params[i].toMap().value("label").toString();
        if(label.contains("Delay",Qt::CaseInsensitive)) delay=i;
        if(label.contains("Bypass",Qt::CaseInsensitive)) bypass=i;
    }
    REQUIRE(delay>=0);
    REQUIRE(bypass>=0);
    REQUIRE(effect->setParameter(delay,0.03125)); // exactly 1500 samples at 48 kHz, spanning processing blocks
    std::vector<float> samples(2*3200);
    samples[0]=0.75f; samples[1]=-0.25f;
    REQUIRE(effect->process(samples));
    CHECK(samples[0]==0);
    CHECK(samples[1]==0);
    CHECK(samples[3000]==0.75f);
    CHECK(samples[3001]==-0.25f);
    effect->setBypassed(true);
    samples.assign(128,0); samples[0]=-.375f; samples[1]=.625f;
    REQUIRE(effect->process(samples));
    CHECK(samples[0]==-.375f);
    CHECK(samples[1]==.625f);
}
