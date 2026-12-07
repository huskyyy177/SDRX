#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

namespace sdrx {

struct SpyServerSettings {
    std::string host = "127.0.0.1";
    int port = 5555;
    int decimation = -1; // Auto follows the lowest decimation the server offers.
    int format = 2; // 1 = U8, 2 = S16, 3 = S24, 4 = F32.
    int gainIndex = -1; // Leave the server's gain alone by default.
};

struct RfspaceSettings {
    std::string host = "127.0.0.1";
    int port = 50000;
    int sampleRate = 245760;
    int bits = 24;
    int attenuationDb = 0;
    int frequencyShiftHz = 0; // Displayed center equals radio center plus this offset.
};

inline constexpr int kRfspaceMinRate = 32'000;
inline constexpr int kRfspaceMaxRate16 = 2'000'000;
inline constexpr int kRfspaceMaxRate24 = 1'333'333;
inline constexpr bool validRfspaceFormat(int rate, int bits) {
    return rate >= kRfspaceMinRate && ((bits == 16 && rate <= kRfspaceMaxRate16)
                                    || (bits == 24 && rate <= kRfspaceMaxRate24));
}
inline void normalizeRfspaceFormat(RfspaceSettings& settings) {
    settings.sampleRate = std::clamp(settings.sampleRate, kRfspaceMinRate, kRfspaceMaxRate16);
    if (settings.sampleRate > kRfspaceMaxRate24) settings.bits = 16;
    else if (settings.bits != 16) settings.bits = 24;
}

inline constexpr bool validRfspaceAttenuation(int db) { return db <= 0 && db >= -30 && db % 10 == 0; }
inline constexpr std::uint64_t kSpyServerMaxFrequency = 0xffffffffULL;
inline constexpr std::uint64_t kRfspaceMaxFrequency = 9'999'999'999ULL;

} // namespace sdrx
