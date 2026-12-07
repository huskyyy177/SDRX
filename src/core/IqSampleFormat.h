#pragma once

#include "core/Types.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace sdrx {

// IQ components are packed without padding unless the container explicitly uses 24-in-32.
struct IqSampleFormat {
    std::string_view name;
    unsigned bytes;
    enum Kind { Signed, Unsigned, Float, SdrAngel24 } kind;
    bool bigEndian = false;

    float component(const std::uint8_t* p) const {
        std::uint64_t bits = 0;
        for (unsigned i = 0; i < bytes; ++i)
            bits |= std::uint64_t(p[bigEndian ? bytes - 1 - i : i]) << (8 * i);
        if (kind == Float) return bytes == 4 ? std::bit_cast<float>(static_cast<std::uint32_t>(bits))
                                             : static_cast<float>(std::bit_cast<double>(bits));
        const auto mid = std::uint64_t(1) << (bytes * 8 - 1);
        if (kind == Unsigned) return static_cast<float>((double(bits) - (double(mid) - 0.5)) / double(mid));
        const auto value = static_cast<std::int64_t>(bits ^ mid) - static_cast<std::int64_t>(mid);
        return static_cast<float>(double(value) / (kind == SdrAngel24 ? 8388608.0 : double(mid)));
    }
    bool decode(const std::uint8_t* p, unsigned stride, std::size_t count, cf32* dst) const {
        for (std::size_t i = 0; i < count; ++i) {
            const auto* pair = p + i * stride;
            const float re = component(pair), im = component(pair + bytes);
            if (kind == Float && (!std::isfinite(re) || !std::isfinite(im))) return false;
            dst[i] = {re, im};
        }
        return true;
    }
};
inline constexpr IqSampleFormat iqSampleFormats[] = {
    {"cf32_le",4,IqSampleFormat::Float}, {"ci16_le",2,IqSampleFormat::Signed},
    {"cu8",1,IqSampleFormat::Unsigned}, {"ci8",1,IqSampleFormat::Signed},
    {"ci24_le",3,IqSampleFormat::Signed}, {"ci32_le",4,IqSampleFormat::Signed}, {"cf64_le",8,IqSampleFormat::Float},
    {"ci16_be",2,IqSampleFormat::Signed,true}, {"ci24_be",3,IqSampleFormat::Signed,true},
    {"ci32_be",4,IqSampleFormat::Signed,true}, {"cf32_be",4,IqSampleFormat::Float,true}, {"cf64_be",8,IqSampleFormat::Float,true},
    {"cu16_le",2,IqSampleFormat::Unsigned}, {"cu16_be",2,IqSampleFormat::Unsigned,true},
    {"cu32_le",4,IqSampleFormat::Unsigned}, {"cu32_be",4,IqSampleFormat::Unsigned,true}
};
inline const IqSampleFormat* iqFormat(std::string_view name) {
    for (const auto& format : iqSampleFormats) if (format.name == name) return &format;
    return nullptr;
}
} // namespace sdrx
