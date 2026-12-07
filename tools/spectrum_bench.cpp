#include "dsp/SpectrumFrameCoalescer.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>

using namespace sdrx;
using Clock = std::chrono::steady_clock;

namespace {
double checksum = 0;
template<class Prepare, class Run>
void measure(size_t n, const char* name, int reps, Prepare prepare, Run run) {
    std::vector<double> times;
    for (int i = -2; i < reps; ++i) {
        prepare();
        auto start = Clock::now();
        run();
        auto end = Clock::now();
        if (i >= 0) times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    std::sort(times.begin(), times.end());
    std::printf("%zu,%s,%d,%.6f,%.6f\n", n, name, reps, times[reps/2], times[size_t(std::ceil(.95 * reps))-1]);
    std::fflush(stdout);
}
}
int main() {
    std::puts("points,operation,iterations,median_ms,p95_ms");
    for (size_t n : {4096, 32768, 1048576, 4194304}) {
        const int reps = n <= 32768 ? 101 : 21;
        std::mt19937 gen(781);
        std::uniform_real_distribution<float> dist(-1.f, 1.f);
        std::vector<cf32> input(n), work(n);
        for (auto& sample : input) sample = {dist(gen), dist(gen)};
        std::unique_ptr<Fft> fft;
        measure(n, "plan", reps, [&]{ fft.reset(); }, [&]{ fft = std::make_unique<Fft>(n); });
        measure(n, "fft", reps, [&]{ work = input; }, [&]{ fft->forward(work.data()); checksum += work[7].real(); });
        fft.reset();
        SpectrumConfig config{n, WindowType::BlackmanHarris, .55f, -1, 0, true};
        config.gpuFft=false;
        std::shared_ptr<const SpectrumFrame> latest;
        auto benchmarkSpectrum=[&](SpectrumEngine& engine,const char* label){
            measure(n, label, reps, []{}, [&]{
                engine.processOwned(input.data(), n, [&](SpectrumFrameLease frame) {
                    checksum += frame->peakDb;
                    latest = std::move(frame);
                });
            });
        };
        SpectrumEngine engine(1024000,config);
        benchmarkSpectrum(engine,"spectrum");
        if (n>=262144) {
            config.gpuFft=true; SpectrumEngine accelerated(1024000,config);
            if (accelerated.usingGpu()) benchmarkSpectrum(accelerated,"spectrum_cufft");
        }
        SpectrumFramePool pool;
        SpectrumFrameLease first, next;
        auto prepareFrame = [&]{
            auto f = pool.acquire();
            *f = *latest;
            return f;
        };
        SpectrumFrameCoalescer coalescer;
        measure(n, "ui_single", reps, [&]{ first = prepareFrame(); }, [&]{ coalescer.push(std::move(first)); checksum += coalescer.take()->peakDb; });
        measure(n, "ui_backlog_pair", reps, [&]{ first = prepareFrame(); next = prepareFrame(); ++next->sequence; }, [&]{
            coalescer.push(std::move(first)); coalescer.push(std::move(next)); checksum += coalescer.take()->peakInput()[17];
        });
    }
    return std::isfinite(checksum) ? 0 : 1;
}
