#include "dsp/SpectrumFrameCoalescer.h"
#include "dsp/WfmStereoDecoder.h"
#include "dsp/StreamKernels.h"
#include <fftw3.h>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <string_view>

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
int main(int argc, char** argv) {
    // Use a fresh process per length for cold startup. The timed region
    // covers plan creation, window, FFT, scaling and first spectrum output.
    if (argc==3 && std::string_view(argv[1])=="--startup") {
        std::size_t n=0;
        const auto arg=std::string_view(argv[2]);
        const auto [p,ec]=std::from_chars(arg.data(),arg.data()+arg.size(),n);
        if (ec!=std::errc{} || p!=arg.data()+arg.size() || n<1024 || n>16384 || (n&(n-1))) return 2;
        std::vector<cf32> input(n,cf32(.25f,0.f));
        SpectrumConfig config{n,WindowType::BlackmanHarris,.55f,-1,0,true};
        config.gpuFft=false;
        std::puts("points,operation,iterations,median_ms,p95_ms");
        std::unique_ptr<SpectrumEngine> engine;
        auto first=[&] {
            engine=std::make_unique<SpectrumEngine>(1024000,config);
            engine->processOwned(input.data(),n,[&](SpectrumFrameLease frame) {checksum+=frame->peakDb;});
        };
        const auto start=Clock::now();
        first();
        const auto cold=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        std::printf("%zu,cold,1,%.6f,%.6f\n",n,cold,cold);
        auto adjacent=config;
        adjacent.fftSize=n==1024 ? 2048:n/2;
        measure(n,"switch",101,[&]{engine=std::make_unique<SpectrumEngine>(1024000,adjacent);},
            [&]{engine.reset();first();});
        return std::isfinite(checksum) ? 0:1;
    }
    const bool small=argc==2 && std::string_view(argv[1])=="--small";
    const bool cpuOnly = small || (argc == 2 && std::string_view(argv[1]) == "--cpu-only");
    if (argc != 1 && !cpuOnly) {
        std::fprintf(stderr, "Usage: sdrx_spectrum_bench [--cpu-only|--small|--startup N]\n");
        return 2;
    }
    spdlog::set_level(spdlog::level::warn); // Keep the CSV free of GPU startup messages.
    std::puts("points,operation,iterations,median_ms,p95_ms");
    if (small) {
        // 100 ms per run in non-aligned chunks, warmed pilot lock.
        constexpr int rate=240000;
        std::vector<float> mpx(rate/10),audio;
        for (size_t i=0;i<mpx.size();++i) {
            const auto t=kTwoPi*i/rate;
            mpx[i]=float(.2*std::sin(1000*t)+.1*std::sin(19000*t)+.2*std::sin(38000*t)*std::sin(2000*t));
        }
        for (bool stereo:{false,true}) {
            WfmStereoDecoder decoder(rate);
            measure(mpx.size(),stereo ? "wfm_stereo":"wfm_mono",101,[]{},[&]{
                for (size_t pos=0;pos<mpx.size();pos+=499) {
                    decoder.process(mpx.data()+pos,std::min<size_t>(499,mpx.size()-pos),audio,stereo);
                    if (!audio.empty()) checksum+=audio.back();
                }
            });
        }
    }
    for (size_t n : {512, 2048}) {
        RealFft real(n);
        std::vector<float> input(n), output(n);
        std::vector<cf32> bins(n / 2 + 1);
        for (size_t i = 0; i < n; ++i) input[i] = std::sin(float(i) * .07f);
        measure(n, "real_roundtrip", 501, []{}, [&]{
            real.forward(input.data(), bins.data());
            real.inverse(bins.data(), output.data());
            checksum += output[7];
        });
    }
    for (size_t n : {1024, 2048, 4096, 8192, 16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304}) {
        if (small && n>16384) break;
        const int reps = small ? 1001 : n <= 32768 ? 201 : n <= 262144 ? 51 : 21;
        std::mt19937 gen(781);
        std::uniform_real_distribution<float> dist(-1.f, 1.f);
        std::vector<cf32> input(n), work(n);
        for (auto& sample : input) sample = {dist(gen), dist(gen)};
        std::unique_ptr<Fft> fft;
        measure(n, "plan", reps, [&]{ fft.reset(); }, [&]{ fft = std::make_unique<Fft>(n); });
        measure(n, "fft", reps, [&]{ work = input; }, [&]{ fft->forward(work.data()); checksum += work[7].real(); });
        fft.reset();
        if (small) {
            std::vector<float> w(n,0.75f);
            std::unique_ptr<fftwf_complex,decltype(&fftwf_free)> mem(fftwf_alloc_complex(2*n),fftwf_free);
            if (!mem) return 3;
            for (const bool separate:{false,true}) {
                auto* src=mem.get();
                auto* dst=separate ? src+n:src;
                auto p=fftwf_plan_dft_1d(int(n),src,dst,FFTW_FORWARD,FFTW_ESTIMATE);
                if (!p) return 4;
                measure(n,separate ? "separate" : "in_place",reps,[&]{
                    std::copy_n(input.data(),n,reinterpret_cast<cf32*>(src));
                },[&]{fftwf_execute(p); checksum+=dst[7][0];});
                measure(n,separate ? "window_separate":"window_in_place",reps,[]{},[&]{
                    detail::streamKernels().windowIq(input.data(),w.data(),reinterpret_cast<cf32*>(src),n);
                    fftwf_execute(p); checksum+=dst[7][0];
                });
                fftwf_destroy_plan(p);
            }
        }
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
        if (!cpuOnly && n>=262144) {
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
