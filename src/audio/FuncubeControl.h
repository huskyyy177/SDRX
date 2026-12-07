#pragma once

#include "core/LocalIqSettings.h"

#include <cstdint>
#include <memory>
#include <string>

namespace sdrx {

class FuncubeControl {
public:
    FuncubeControl();
    ~FuncubeControl();
    bool open(AudioIqKind kind, std::string& error);
    bool configure(const AudioIqSettings& settings);
    bool tune(std::uint32_t frequency);
    void close();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sdrx
