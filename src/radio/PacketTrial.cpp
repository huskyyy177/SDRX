#include "radio/PacketTrial.h"
#include "radio/Packet.h"
#include "radio/Transmit.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <stdexcept>

namespace sdrx::radio {
PacketTrialResult measurePacketErrors(int packets, double snrDb, std::uint32_t seed, const std::atomic<bool>& cancel) {
    if (packets<1 || packets>128 || !(snrDb>=-30 && snrDb<=60)) throw std::invalid_argument("误包率测试参数无效");
    constexpr int rate = 48000;
    constexpr int samplesPerSymbol = rate/1200;
    std::mt19937 rng(seed);
    std::normal_distribution<float> gaussian;
    FskReceiver receiver(FskMode::Packet, rate);
    std::array<cf32,512> block;
    PacketTrialResult result;
    for (int i=0; i<packets; ++i) {
        TxChannel channel;
        channel.mode = TxMode::Packet;
        channel.destination = "TEST";
        channel.text = "SDRX-PER " + std::to_string(seed) + " " + std::to_string(i);
        const std::string expected = channel.source + ">" + channel.destination + ":" + channel.text;
        TxMixer generator(std::span(&channel,1), rate);
        auto remaining = samplesPerSymbol * packetSymbols(channel.source, channel.destination, channel.text).size();
        bool decoded = false;
        // Each generated FM packet has constant envelope. Measure its amplitude
        // to define SNR across the full complex input bandwidth.
        const float noiseRatio = float(std::pow(10.,-snrDb/20)/std::sqrt(2.));
        while (remaining) {
            if (cancel) return result;
            auto samples = std::span(block).first(std::min(remaining,block.size()));
            generator.read(samples);
            const float sigma = std::abs(samples.front()) * noiseRatio;
            for (auto& z : samples) {
                const float iNoise = gaussian(rng), qNoise = gaussian(rng);
                z += cf32(iNoise*sigma,qNoise*sigma);
            }
            receiver.feed(samples, [&](const Message& m){ if (m.text == expected) decoded = true; });
            remaining -= samples.size();
        }
        ++result.sent;
        if (decoded) ++result.received;
    }
    return result;
}
}
