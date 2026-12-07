#pragma once

#include <miniaudio.h>
#include <string>

namespace sdrx {

inline std::string audioEndpointKey(ma_backend backend, const ma_device_id& id) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(&id);
    size_t size = sizeof(id);
    while (size && bytes[size - 1] == 0) --size;
    static constexpr char hex[] = "0123456789abcdef";
    std::string key = std::to_string(backend) + ":";
    for (size_t i = 0; i < size; ++i) {
        key += hex[bytes[i] >> 4];
        key += hex[bytes[i] & 15];
    }
    return key;
}

} // namespace sdrx
