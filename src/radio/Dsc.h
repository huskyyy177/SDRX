#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sdrx::radio {
// Receive-only ITU-R M.493 framing. Each bit is in arrival order, before any NRZI processing.
class DscFramer {
public:
    std::optional<std::string> bit(bool level);
private:
    std::uint32_t history_ = 0;
    int sinceSync_ = 0, slot_ = -1;
    bool invert_ = false;
    std::array<int,5> direct_{};
    std::vector<int> fields_;
};
}
