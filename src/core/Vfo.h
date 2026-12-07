#pragma once
#include <string>
#include <string_view>

namespace sdrx {
// Stable channel IDs also identify monitor/recording routes. Removing C never renames D.
inline constexpr int kMaxVfos = 16;
inline bool validVfo(int id) { return id >= 0 && id < kMaxVfos; }
inline std::string vfoName(int id) { return validVfo(id) ? std::string(1, char('A' + id)) : std::string{}; }
inline int vfoId(std::string_view name) {
    return name.size() == 1 && validVfo(name[0] - 'A') ? name[0] - 'A' : -1;
}
enum class AudioRoute : int { Mix = -1, A = 0, B = 1 };
inline AudioRoute vfoRoute(int id) { return static_cast<AudioRoute>(id); }
} // namespace sdrx
