#include "dsp/GpuFft.h"
#ifdef SDRX_CUFFT_HEADERS
#include <cuda_runtime_api.h>
#include <cufft.h>
#include <QDir>
#include <QLibrary>
#include <spdlog/spdlog.h>
#endif

namespace sdrx {
struct GpuFft::State {
#ifdef SDRX_CUFFT_HEADERS
    QLibrary runtime, fft;
    decltype(&cudaMalloc) allocate = nullptr;
    decltype(&cudaFree) release = nullptr;
    decltype(&cudaMemcpy) copy = nullptr;
    decltype(&cufftPlan1d) plan1d = nullptr;
    decltype(&cufftDestroy) destroy = nullptr;
    decltype(&cufftExecC2C) execute = nullptr;
    cufftComplex* buffer = nullptr;
    cufftHandle plan = 0;
    std::size_t bytes = 0;
    ~State() {
        if (plan) destroy(plan);
        if (buffer) release(buffer);
    }
    bool open(const QString& dir, int cudaMajor, int fftMajor, std::size_t size) {
        runtime.setFileName(QDir(dir).filePath(QStringLiteral("cudart64_%1.dll").arg(cudaMajor)));
        fft.setFileName(QDir(dir).filePath(QStringLiteral("cufft64_%1.dll").arg(fftMajor)));
        if (!runtime.load() || !fft.load()) return false;
        allocate = reinterpret_cast<decltype(allocate)>(runtime.resolve("cudaMalloc"));
        release = reinterpret_cast<decltype(release)>(runtime.resolve("cudaFree"));
        copy = reinterpret_cast<decltype(copy)>(runtime.resolve("cudaMemcpy"));
        plan1d = reinterpret_cast<decltype(plan1d)>(fft.resolve("cufftPlan1d"));
        destroy = reinterpret_cast<decltype(destroy)>(fft.resolve("cufftDestroy"));
        execute = reinterpret_cast<decltype(execute)>(fft.resolve("cufftExecC2C"));
        if (!allocate || !release || !copy || !plan1d || !destroy || !execute) return false;
        bytes = size * sizeof(cufftComplex);
        if (allocate(reinterpret_cast<void**>(&buffer), bytes) != cudaSuccess) return false;
        return plan1d(&plan, static_cast<int>(size), CUFFT_C2C, 1) == CUFFT_SUCCESS;
    }
#endif
};
GpuFft::GpuFft(std::unique_ptr<State> state) : state_(std::move(state)) {}
GpuFft::~GpuFft() = default;
std::unique_ptr<GpuFft> GpuFft::create(std::size_t size) {
#ifdef SDRX_CUFFT_HEADERS
    const QString path = qEnvironmentVariable("CUDA_PATH");
    if (path.isEmpty() || !QDir::isAbsolutePath(path)) return {};
    for (auto subdir : {"bin/x64", "bin"}) {
        for (int major : {13, 12}) {
            auto state = std::make_unique<State>();
            if (state->open(QDir(path).filePath(subdir), major, major - 1, size)) {
                spdlog::info("Spectrum FFT: cuFFT, {} points", size);
                return std::unique_ptr<GpuFft>(new GpuFft(std::move(state)));
            }
        }
    }
#else
    (void)size;
#endif
    return {};
}
bool GpuFft::forward(const cf32* input, cf32* output) {
#ifdef SDRX_CUFFT_HEADERS
    static_assert(sizeof(cf32) == sizeof(cufftComplex));
    auto& s = *state_;
    return s.copy(s.buffer, input, s.bytes, cudaMemcpyHostToDevice) == cudaSuccess
        && s.execute(s.plan, s.buffer, s.buffer, CUFFT_FORWARD) == CUFFT_SUCCESS
        && s.copy(output, s.buffer, s.bytes, cudaMemcpyDeviceToHost) == cudaSuccess;
#else
    (void)input; (void)output; return false;
#endif
}
}
