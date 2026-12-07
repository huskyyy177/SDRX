#include "ui/Palette.h"

#include <algorithm>
#include <array>

namespace sdrx {
namespace {

struct Stop {
    float position;
    float r;
    float g;
    float b;
};

using Stops = std::vector<Stop>;

const Stops& stopsFor(int index) {
    static const Stops aurora = {
        {0.00f, 0.015f, 0.020f, 0.045f},
        {0.18f, 0.025f, 0.075f, 0.160f},
        {0.36f, 0.000f, 0.220f, 0.320f},
        {0.55f, 0.020f, 0.520f, 0.470f},
        {0.73f, 0.300f, 0.780f, 0.430f},
        {0.88f, 0.880f, 0.900f, 0.360f},
        {1.00f, 1.000f, 0.980f, 0.900f},
    };
    static const Stops ember = {
        {0.00f, 0.020f, 0.010f, 0.030f},
        {0.22f, 0.180f, 0.030f, 0.260f},
        {0.43f, 0.520f, 0.060f, 0.240f},
        {0.62f, 0.850f, 0.240f, 0.090f},
        {0.80f, 0.980f, 0.580f, 0.080f},
        {0.93f, 1.000f, 0.900f, 0.350f},
        {1.00f, 1.000f, 1.000f, 0.920f},
    };
    static const Stops ice = {
        {0.00f, 0.005f, 0.015f, 0.035f},
        {0.25f, 0.015f, 0.080f, 0.220f},
        {0.48f, 0.020f, 0.300f, 0.560f},
        {0.68f, 0.120f, 0.650f, 0.850f},
        {0.85f, 0.520f, 0.900f, 0.980f},
        {1.00f, 0.950f, 1.000f, 1.000f},
    };
    static const Stops classic = {
        {0.00f, 0.01f, 0.01f, 0.02f}, {0.24f, 0.04f, 0.08f, 0.39f},
        {0.44f, 0.08f, 0.42f, 0.78f}, {0.60f, 0.14f, 0.82f, 0.52f},
        {0.76f, 0.96f, 0.91f, 0.25f}, {0.90f, 1.00f, 0.38f, 0.13f},
        {1.00f, 1.00f, 0.95f, 0.93f},
    };
    static const Stops phosphor = {
        {0.00f, 0.02f, 0.05f, 0.04f}, {0.36f, 0.05f, 0.23f, 0.16f},
        {0.65f, 0.21f, 0.61f, 0.32f}, {0.90f, 0.69f, 0.94f, 0.43f},
        {1.00f, 0.97f, 1.00f, 0.77f},
    };
    switch (index) {
    case 3: return classic;
    case 4: return phosphor;
    case 1:
        return ember;
    case 2:
        return ice;
    default:
        return aurora;
    }
}

float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

} // namespace

std::vector<std::uint8_t> makeColormap(int index) {
    const Stops& stops = stopsFor(index);
    std::vector<std::uint8_t> map(256 * 4, 255);
    for (int i = 0; i < 256; ++i) {
        const float position = static_cast<float>(i) / 255.0f;
        std::size_t next = 1;
        while (next + 1 < stops.size() && stops[next].position < position) {
            ++next;
        }
        const Stop& a = stops[next - 1];
        const Stop& b = stops[next];
        const float span = std::max(1.0e-5f, b.position - a.position);
        const float t = std::clamp((position - a.position) / span, 0.0f, 1.0f);
        const float eased = t * t * (3.0f - 2.0f * t);
        map[i * 4 + 0] = static_cast<std::uint8_t>(std::clamp(lerp(a.r, b.r, eased), 0.0f, 1.0f) * 255.0f);
        map[i * 4 + 1] = static_cast<std::uint8_t>(std::clamp(lerp(a.g, b.g, eased), 0.0f, 1.0f) * 255.0f);
        map[i * 4 + 2] = static_cast<std::uint8_t>(std::clamp(lerp(a.b, b.b, eased), 0.0f, 1.0f) * 255.0f);
        map[i * 4 + 3] = 255;
    }
    return map;
}

const char* colormapName(int index) {
    switch (index) {
    case 1:
        return "Ember";
    case 2:
        return "Ice";
    case 3: return "Classic";
    case 4: return "Phosphor";
    case 5: return "Custom";
    default:
        return "Aurora";
    }
}

} // namespace sdrx
