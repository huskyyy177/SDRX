// Standalone C++20 consumer. No device, Qt or receiver configuration needed.
#include "analysis/AnalysisEngine.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    using namespace sdrx::audio;
    using namespace std::chrono_literals;
    auto stream = std::make_shared<AudioStream>();
    AnalysisWorker worker(stream);
    Settings options;
    options.generator.enabled = true;
    options.testHz = 997.25;
    options.fftSize = 8192;
    if (argc>1) {
        const std::string_view rate(argv[1]);
        const auto parsed=std::from_chars(rate.data(),rate.data()+rate.size(),options.sampleRate);
        if (parsed.ec!=std::errc{} || parsed.ptr!=rate.data()+rate.size() ||
            options.sampleRate<8000 || options.sampleRate>192000) return 2;
    }
    // Enough time for at least three complete windows at any sample rate.
    const auto target=std::max<std::uint64_t>(options.sampleRate,2*options.fftSize);
    worker.start(options);

    // Wait for the requested observation period and a complete lock.
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        auto update = worker.take();
        if (!update.error.empty()) {
            std::cerr << update.error << '\n';
            return 1;
        }
        if (update.changed && update.latest && update.latest->end >= target) {
            const auto& frame = *update.latest;
            const auto& tone = frame.tone;
            std::cout << std::fixed << std::setprecision(5)
                      << options.sampleRate << " Hz PCM, frames [" << frame.end - options.fftSize << ", " << frame.end
                      << ")  " << tone.frequencyHz << " Hz  THD " << tone.thdPercent
                      << " %  SNR " << tone.snrDb << " dB\n";
            return tone.state == ToneState::Locked &&
                   std::abs(tone.frequencyHz - options.testHz) < 0.01 &&
                   std::abs(tone.thdPercent - options.generator.harmonicPercent) < 0.02
                   ? 0 : 1;
        }
        std::this_thread::sleep_for(10ms);
    }
    std::cerr << "Timed out waiting for an analysis frame\n";
    return 1;
}
