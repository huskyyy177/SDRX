#pragma once
#include <array>
#include <optional>
#include <string>

namespace sdrx::radio {
class NavtexFramer {
public:
    std::optional<std::string> bit(bool mark);
private:
    unsigned history_=0, bits_=0;
    bool locked_=false, inverted_=false, direct_=true, figures_=false;
    std::array<int,3> pending_{};
    unsigned stored_=0, oldest_=0, errors_=0;
    std::string text_;
};
}
