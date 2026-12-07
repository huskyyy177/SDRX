#pragma once

#include <cstdint>
#include <vector>

namespace sdrx {

// 256-entry RGBA8 color map used by the waterfall shader.
std::vector<std::uint8_t> makeColormap(int index);
const char* colormapName(int index);

} // namespace sdrx
