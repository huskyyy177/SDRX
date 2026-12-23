#pragma once
#include "core/Types.h"
#include "dsp/Resampler.h"
#include "radio/ReceiverBuffers.h"
#include <array>
#include <filesystem>
#include <span>

namespace sdrx::radio {
bool terrestrialAvailable();
bool etiAvailable();
bool terrestrialWidth(bool t2, int khz);

class TerrestrialReceiver {
public:
    TerrestrialReceiver(bool t2, int khz, double rate, const std::filesystem::path& path);
    ~TerrestrialReceiver();
    void finish();
    void feed(std::span<const cf32> iq);
    uint64_t packets() const { return packets_; }
    std::string status() const;
private:
    void push(const cf32* data,std::size_t count);
    OrderedFileWriter file_;
    void* decoder_ = nullptr;
    uint64_t packets_ = 0;
    bool failed_ = false;
};

class BroadcastProgram {
public:
    BroadcastProgram(bool t2, int khz, double rate, const std::filesystem::path& path);
    BroadcastProgram(double rate, const std::filesystem::path& eti);
    ~BroadcastProgram();
    cf32 next();
private:
    using Read = int(*)(void*, cf32*, size_t);
    using Close = void(*)(void*);
    void* encoder_ = nullptr;
    Read read_ = nullptr;
    Close close_ = nullptr;
    RationalResampler real_, imag_;
    std::array<cf32, 8192> input_;
    std::array<float, 8192> scratch_;
    std::vector<float> i_, q_;
    size_t cursor_ = 0;
};
}
