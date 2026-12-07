#include "dsp/LiquidDsp.h"
#include "dsp/StreamKernels.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#if defined(_WIN32) && defined(SDRX_WITH_LIQUID) && SDRX_WITH_LIQUID
#include <windows.h>
#endif

namespace sdrx {
namespace {
struct LiquidApi {
    using Create = void* (*)(float);
    using Destroy = int (*)(void*);
    using Reset = int (*)(void*);
    using Block = int (*)(void*, const cf32*, unsigned, float*);
    Create create = nullptr;
    Destroy destroy = nullptr;
    Reset reset = nullptr;
    Block block = nullptr;
    std::string version;
    std::string status = "liquid-dsp disabled at build time; native FM";

#if defined(_WIN32) && defined(SDRX_WITH_LIQUID) && SDRX_WITH_LIQUID
    HMODULE module = nullptr;
    LiquidApi() {
        status = "liquid-dsp executable path unavailable; native FM";
        // Only the explicitly deployed DLL beside the executable is eligible.
        // Do not discover libraries through the process working directory/PATH.
        std::wstring executable(32768, L'\0');
        const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (!length || length >= executable.size()) return;
        executable.resize(length);
        const auto separator = executable.find_last_of(L"/\\");
        if (separator == std::wstring::npos) return;
        const auto path = executable.substr(0, separator + 1) + L"libliquid.dll";
        module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) {
            status = "liquid-dsp DLL unavailable (Windows error " + std::to_string(GetLastError()) + "); native FM";
            return;
        }
        const auto getVersion = reinterpret_cast<const char* (*)()>(GetProcAddress(module, "liquid_libversion"));
        const auto getVersionNumber = reinterpret_cast<int (*)()>(GetProcAddress(module, "liquid_libversion_number"));
        create = reinterpret_cast<Create>(GetProcAddress(module, "freqdem_create"));
        destroy = reinterpret_cast<Destroy>(GetProcAddress(module, "freqdem_destroy"));
        reset = reinterpret_cast<Reset>(GetProcAddress(module, "freqdem_reset"));
        block = reinterpret_cast<Block>(GetProcAddress(module, "freqdem_demodulate_block"));
        // This cross-toolchain ABI has been verified with the pinned build.
        // An unknown library version must leave the native path available.
        if (!create || !destroy || !reset || !block || !getVersion || !getVersionNumber
            || getVersionNumber() != 0x010803) {
            FreeLibrary(module);
            module = nullptr;
            create = nullptr;
            destroy = nullptr;
            reset = nullptr;
            block = nullptr;
            status = "liquid-dsp ABI/version mismatch (requires 1.8.3); native FM";
            return;
        }
        version = getVersion();
        status = "liquid-dsp " + version + " FM block backend";
    }
    ~LiquidApi() { if (module) FreeLibrary(module); }
#endif
};

LiquidApi& liquidApi() { static LiquidApi api; return api; }
} // namespace

FmDiscriminator::FmDiscriminator(double sampleRate, double deviation, bool preferLiquid) {
    if (!std::isfinite(sampleRate) || !std::isfinite(deviation) || sampleRate <= 0.0 || deviation <= 0.0)
        throw std::invalid_argument("FM rate and deviation must be finite and positive");
    gain_ = static_cast<float>(sampleRate / (kTwoPi * deviation));
    auto& api = liquidApi();
    if (preferLiquid && api.create) {
        liquidHandle_ = api.create(static_cast<float>(deviation / sampleRate));
        if (!liquidHandle_) throw std::runtime_error("liquid-dsp could not create the FM demodulator");
    }
}

FmDiscriminator::~FmDiscriminator() {
    if (liquidHandle_) liquidApi().destroy(liquidHandle_);
}

void FmDiscriminator::reset() {
    previous_ = {};
    if (liquidHandle_) liquidApi().reset(liquidHandle_);
}

void FmDiscriminator::process(const cf32* input, std::size_t count, float* output) {
    static_assert(sizeof(cf32) == sizeof(float) * 2);
    if (liquidHandle_) {
        while (count) {
            const auto chunk = static_cast<unsigned>(std::min<std::size_t>(count, std::numeric_limits<unsigned>::max()));
            if (liquidApi().block(liquidHandle_, input, chunk, output) != 0)
                throw std::runtime_error("liquid-dsp FM demodulation failed");
            input += chunk;
            output += chunk;
            count -= chunk;
        }
        return;
    }
    detail::streamKernels().fm(input, output, count, previous_, gain_);
}

bool FmDiscriminator::liquidAvailable() { return liquidApi().create != nullptr; }
std::string FmDiscriminator::liquidVersion() { return liquidApi().version; }
std::string FmDiscriminator::liquidStatus() { return liquidApi().status; }

} // namespace sdrx
