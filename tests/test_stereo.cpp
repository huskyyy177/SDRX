#include "dsp/Demodulator.h"
#include "dsp/WfmStereoDecoder.h"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

using namespace sdrx;

namespace {
constexpr double audioRate = 48000.0;

std::vector<float> makeStereoMultiplex(double rate, double seconds, bool pilot = true,
                                      double pilotOffset = 0.0, double phase = 0.37) {
    std::vector<float> result(static_cast<std::size_t>(std::llround(rate * seconds)));
    for (std::size_t i = 0; i < result.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        const double left = 0.25 * std::sin(kTwoPi * 1000.0 * t);
        const double right = 0.25 * std::sin(kTwoPi * 2000.0 * t);
        const double pilotPhase = kTwoPi * (19000.0 + pilotOffset) * t + phase;
        result[i] = static_cast<float>(0.5 * (left + right)
            + 0.5 * (left - right) * std::sin(2.0 * pilotPhase)
            + (pilot ? 0.1 * std::sin(pilotPhase) : 0.0));
    }
    return result;
}

double channelAmplitude(const std::vector<float>& interleaved, unsigned channel,
                        double frequency, std::size_t skipFrames = 19200) {
    const std::size_t frames = interleaved.size() / 2;
    if (frames <= skipFrames) return 0.0;
    const double coefficient = 2.0 * std::cos(kTwoPi * frequency / audioRate);
    double s1 = 0.0, s2 = 0.0;
    for (std::size_t i = skipFrames; i < frames; ++i) {
        const double s0 = interleaved[i * 2 + channel] + coefficient * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double power = std::max(0.0, s1 * s1 + s2 * s2 - coefficient * s1 * s2);
    return 2.0 * std::sqrt(power) / static_cast<double>(frames - skipFrames);
}

std::vector<cf32> fmModulate(const std::vector<float>& multiplex, double rate) {
    std::vector<cf32> iq(multiplex.size());
    double phase = 0.0;
    for (std::size_t i = 0; i < multiplex.size(); ++i) {
        phase += kTwoPi * 75000.0 * multiplex[i] / rate;
        iq[i] = 0.4f * cf32(static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase)));
    }
    return iq;
}

std::vector<float> receiveStereo(Demodulator& receiver, const std::vector<cf32>& iq) {
    std::vector<float> result, block;
    for (std::size_t i = 0; i < iq.size(); i += 4096) {
        receiver.processStereo(iq.data() + i, std::min<std::size_t>(4096, iq.size() - i), block);
        result.insert(result.end(), block.begin(), block.end());
    }
    return result;
}
}

TEST_CASE("WFM pilot PLL separates stereo channels with frequency error", "[dsp][stereo]") {
    for (const double pilotOffset : {-2.0, 0.0, 2.0}) {
        CAPTURE(pilotOffset);
        constexpr double rate = 240000.0;
        const auto input = makeStereoMultiplex(rate, 1.0, true, pilotOffset);
        WfmStereoDecoder decoder(rate);
        std::vector<float> output;
        decoder.process(input.data(), input.size(), output, true, false, 75.0);
        REQUIRE(output.size() == 96000);
        REQUIRE(decoder.locked());
        REQUIRE(decoder.blend() > 0.9);
        const double leftWanted = channelAmplitude(output, 0, 1000.0);
        const double rightWanted = channelAmplitude(output, 1, 2000.0);
        REQUIRE(leftWanted > 0.23);
        REQUIRE(rightWanted > 0.23);
        REQUIRE(channelAmplitude(output, 0, 2000.0) < leftWanted * 0.032);
        REQUIRE(channelAmplitude(output, 1, 1000.0) < rightWanted * 0.032);
        REQUIRE(channelAmplitude(output, 0, 19000.0) < 0.001);
    }
}

TEST_CASE("WFM stereo decoding is independent of input block boundaries", "[dsp][stereo]") {
    constexpr double rate = 192000.0;
    const auto input = makeStereoMultiplex(rate, 1.0, true, 1.0);
    WfmStereoDecoder contiguous(rate), streamed(rate);
    std::vector<float> reference, output, chunk;
    contiguous.process(input.data(), input.size(), reference, true, true, 50.0);
    for (std::size_t offset = 0; offset < input.size();) {
        const std::size_t count = std::min(input.size() - offset, 1 + (offset * 37) % 4096);
        streamed.process(input.data() + offset, count, chunk, true, true, 50.0);
        output.insert(output.end(), chunk.begin(), chunk.end());
        offset += count;
        const auto frames = static_cast<std::size_t>(std::ceil(offset * audioRate / rate - 1.0e-10));
        REQUIRE(output.size() == frames * 2);
    }
    REQUIRE(output == reference);
    REQUIRE(streamed.locked() == contiguous.locked());
    REQUIRE(streamed.blend() == contiguous.blend());
    streamed.reset();
    streamed.process(input.data(), input.size(), chunk, true, true, 50.0);
    REQUIRE(chunk == reference);
}

TEST_CASE("Absent pilot and disabled stereo fall back to identical mono channels", "[dsp][stereo]") {
    constexpr double rate = 240000.0;
    for (const bool stereoEnabled : {false, true}) {
        CAPTURE(stereoEnabled);
        const auto input = makeStereoMultiplex(rate, 1.0, !stereoEnabled);
        WfmStereoDecoder decoder(rate);
        std::vector<float> output;
        decoder.process(input.data(), input.size(), output, stereoEnabled, false, 75.0);
        REQUIRE(output.size() == 96000);
        REQUIRE(decoder.blend() < 0.001);
        if (stereoEnabled) REQUIRE_FALSE(decoder.locked());
        for (std::size_t i = 0; i < output.size(); i += 2) REQUIRE(output[i] == output[i + 1]);
        REQUIRE(channelAmplitude(output, 0, 1000.0) > 0.12);
        REQUIRE(channelAmplitude(output, 0, 2000.0) > 0.12);
    }
}

TEST_CASE("Lost pilot releases stereo lock and smoothly returns to mono", "[dsp][stereo]") {
    constexpr double rate = 240000.0;
    WfmStereoDecoder decoder(rate);
    auto input = makeStereoMultiplex(rate, 1.0);
    std::vector<float> output;
    decoder.process(input.data(), input.size(), output, true, false, 75.0);
    REQUIRE(decoder.locked());
    input = makeStereoMultiplex(rate, 1.0, false);
    decoder.process(input.data(), input.size(), output, true, false, 75.0);
    REQUIRE_FALSE(decoder.locked());
    REQUIRE(decoder.blend() < 0.001);
    double maximumDifference = 0.0;
    for (std::size_t i = 19200; i < output.size() / 2; ++i)
        maximumDifference = std::max(maximumDifference, std::abs(static_cast<double>(output[i * 2] - output[i * 2 + 1])));
    REQUIRE(maximumDifference < 0.001);
}

TEST_CASE("Low-rate WFM multiplex remains valid mono when stereo cannot fit", "[dsp][stereo]") {
    constexpr double rate = 96000.0;
    std::vector<float> input(96000);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = static_cast<float>(0.25 * std::sin(kTwoPi * 10000.0 * i / rate));
    WfmStereoDecoder decoder(rate);
    std::vector<float> output;
    decoder.process(input.data(), input.size(), output, true, false, 75.0);
    REQUIRE(output.size() == 96000);
    REQUIRE_FALSE(decoder.locked());
    REQUIRE(decoder.blend() == 0.0);
    REQUIRE(std::all_of(output.begin(), output.end(), [](float value) { return std::isfinite(value); }));
    for (std::size_t i = 0; i < output.size(); i += 2) REQUIRE(output[i] == output[i + 1]);
    REQUIRE(channelAmplitude(output, 0, 10000.0) > 0.24);
}

TEST_CASE("Live WFM stereo and deemphasis changes preserve playback and recover separation", "[dsp][stereo]") {
    constexpr double rate = 240000.0;
    const auto input = makeStereoMultiplex(rate, 1.0);
    WfmStereoDecoder decoder(rate);
    std::vector<float> output;
    decoder.process(input.data(), input.size(), output, true, false, 75.0);
    REQUIRE(decoder.locked());
    REQUIRE(decoder.blend() > 0.9);

    decoder.process(input.data(), input.size(), output, false, true, 50.0);
    REQUIRE(output.size() == 96000);
    REQUIRE(decoder.blend() < 0.001);
    REQUIRE(std::all_of(output.begin(), output.end(), [](float value) { return std::isfinite(value); }));
    double maximumDifference = 0.0;
    for (std::size_t i = 19200; i < output.size() / 2; ++i)
        maximumDifference = std::max(maximumDifference,
            std::abs(static_cast<double>(output[i * 2] - output[i * 2 + 1])));
    REQUIRE(maximumDifference < 0.001);
    REQUIRE(channelAmplitude(output, 0, 1000.0) > 0.10);
    REQUIRE(channelAmplitude(output, 0, 2000.0) > 0.09);

    decoder.process(input.data(), input.size(), output, true, true, 50.0);
    REQUIRE(output.size() == 96000);
    REQUIRE(decoder.locked());
    REQUIRE(decoder.blend() > 0.9);
    REQUIRE(std::all_of(output.begin(), output.end(), [](float value) { return std::isfinite(value); }));
    const double leftWanted = channelAmplitude(output, 0, 1000.0);
    const double rightWanted = channelAmplitude(output, 1, 2000.0);
    REQUIRE(leftWanted > 0.20);
    REQUIRE(rightWanted > 0.18);
    REQUIRE(channelAmplitude(output, 0, 2000.0) < leftWanted * 0.032);
    REQUIRE(channelAmplitude(output, 1, 1000.0) < rightWanted * 0.032);
}

TEST_CASE("WFM IQ receiver exposes stereo while other modes duplicate mono", "[dsp][stereo]") {
    constexpr double rate = 240000.0;
    DemodParams params;
    params.mode = DemodMode::Wfm;
    params.offsetHz = 0.0;
    params.bandwidthHz = 200000.0;
    params.squelchDb = -140.0;
    params.deemphasis = false;
    params.wfmStereo = true;
    const auto input = fmModulate(makeStereoMultiplex(rate, 1.0), rate);
    Demodulator receiver(rate, params);
    const auto stereo = receiveStereo(receiver, input);
    REQUIRE(stereo.size() == 96000);
    REQUIRE(receiver.stereoLocked());
    REQUIRE(receiver.stereoBlend() > 0.9);
    REQUIRE(channelAmplitude(stereo, 0, 1000.0) > 0.22);
    REQUIRE(channelAmplitude(stereo, 1, 2000.0) > 0.22);
    REQUIRE(channelAmplitude(stereo, 0, 2000.0) < 0.015);
    REQUIRE(channelAmplitude(stereo, 1, 1000.0) < 0.015);

    params.mode = DemodMode::Nfm;
    params.bandwidthHz = 12500.0;
    Demodulator monoReceiver(rate, params);
    std::vector<cf32> narrowInput(24000);
    double phase = 0.0;
    for (std::size_t i = 0; i < narrowInput.size(); ++i) {
        phase += kTwoPi * 2500.0 * std::sin(kTwoPi * 1000.0 * i / rate) / rate;
        narrowInput[i] = 0.4f * cf32(static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase)));
    }
    const auto mono = receiveStereo(monoReceiver, narrowInput);
    REQUIRE(mono.size() == 9600);
    REQUIRE_FALSE(monoReceiver.stereoLocked());
    for (std::size_t i = 0; i < mono.size(); i += 2) REQUIRE(mono[i] == mono[i + 1]);

    // Reusing a receiver must discard the previous station's pilot lock and
    // both stereo resampler histories when its demodulation mode changes.
    receiver.setParams(params);
    const auto switched = receiveStereo(receiver, narrowInput);
    REQUIRE(switched.size() == mono.size());
    REQUIRE_FALSE(receiver.stereoLocked());
    REQUIRE(receiver.stereoBlend() == 0.0);
    REQUIRE(switched == mono);
}

TEST_CASE("WFM deemphasis supports both broadcast time constants", "[dsp][stereo]") {
    constexpr double rate = 240000.0;
    std::vector<float> input(240000);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = static_cast<float>(0.25 * std::sin(kTwoPi * 10000.0 * i / rate));
    WfmStereoDecoder decoder50(rate), decoder75(rate), decoderOff(rate);
    std::vector<float> output50, output75, outputOff;
    decoder50.process(input.data(), input.size(), output50, false, true, 50.0);
    decoder75.process(input.data(), input.size(), output75, false, true, 75.0);
    decoderOff.process(input.data(), input.size(), outputOff, false, false, 75.0);
    const double amplitude50 = channelAmplitude(output50, 0, 10000.0);
    const double amplitude75 = channelAmplitude(output75, 0, 10000.0);
    const double amplitudeOff = channelAmplitude(outputOff, 0, 10000.0);
    REQUIRE(amplitudeOff > 0.24);
    REQUIRE(amplitude50 > 0.04);
    REQUIRE(amplitude50 < amplitudeOff * 0.4);
    REQUIRE(amplitude75 / amplitude50 > 0.62);
    REQUIRE(amplitude75 / amplitude50 < 0.82);
}

TEST_CASE("Mono suspends the difference resampler and resumes at arbitrary fractional block phases", "[stereo][clock]") {
    for (double rate:{192000.,240000.,250001.}) {
        const auto signal=makeStereoMultiplex(rate,1.8,true,2.);
        WfmStereoDecoder d(rate);
        std::vector<float> output,collected;
        std::size_t done=0,outFrames=0;
        for (const bool stereo:{true,false,true,false,true}) {
            const auto end=std::min(signal.size(),done+std::size_t(rate*.35)+17);
            collected.clear();
            while (done<end) {
                const auto n=std::min<std::size_t>(487,end-done);
                d.process(signal.data()+done,n,output,stereo,false);
                done+=n;
                outFrames+=output.size()/2;
                collected.insert(collected.end(),output.begin(),output.end());
            }
            REQUIRE(d.locked());
            REQUIRE(d.processingDifference()==stereo);
            REQUIRE(std::abs(double(outFrames)-done*48000./rate)<1.01);
            REQUIRE(std::all_of(collected.begin(),collected.end(),[](float f){return std::isfinite(f) && std::abs(f)<1.5f;}));
            if (!stereo) {
                for (auto i=collected.size()-400;i<collected.size();i+=2) CHECK(collected[i]==collected[i+1]);
            } else {
                CHECK(channelAmplitude(collected,0,1000.,13000)>.2);
                CHECK(channelAmplitude(collected,1,2000.,13000)>.2);
                CHECK(channelAmplitude(collected,1,1000.,13000)<.018);
            }
        }
    }
}
