#pragma once

#include "core/Types.h"
#include <cstddef>
#include <string>

namespace sdrx {

// Uses liquid-dsp's block C API when the optional library is deployed. All
// complex values cross that ABI as pointers, never as compiler-specific
// complex return values or by-value arguments.
class FmDiscriminator {
public:
    FmDiscriminator(double sampleRate, double deviation, bool preferLiquid = true);
    ~FmDiscriminator();
    FmDiscriminator(const FmDiscriminator&) = delete;
    FmDiscriminator& operator=(const FmDiscriminator&) = delete;

    void reset();
    void process(const cf32* input, std::size_t count, float* output);
    bool usingLiquid() const { return liquidHandle_ != nullptr; }
    static bool liquidAvailable();
    static std::string liquidVersion();
    static std::string liquidStatus();

private:
    void* liquidHandle_ = nullptr;
    cf32 previous_{};
    float gain_ = 1.0f;
};

} // namespace sdrx
