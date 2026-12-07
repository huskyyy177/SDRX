#pragma once

#include <string>

namespace sdrx {

enum class AudioIqKind { SoundCard, FuncubePro, FuncubePlus };

struct AudioIqSettings {
    std::string inputId;
    int sampleRate = 96000;
    bool swapIq = false;
    int ppm = 0;
    int lna = 8;  // Pro gain code; Pro+ on/off.
    bool mixer = false;
    int ifGain = 0;
    bool biasTee = false;
};

inline constexpr bool validAudioIqRate(int rate) {
    return rate == 44100 || rate == 48000 || rate == 88200 || rate == 96000 || rate == 176400 || rate == 192000;
}
inline constexpr bool validFuncubeProGain(int value) { return value == 0 || value == 1 || (value >= 4 && value <= 14); }

struct AorIqSettings {
    int serialPort = 0; // 0 follows hardware detection.
    int sampleRate = 0;  // 0 uses the first native rate advertised by the receiver.
    int antenna = -1;    // Default uses current device settings.
    int attenuator = -1;
    int frequencyShiftHz = 0; // Displayed center equals radio center plus this offset.
};

} // namespace sdrx
