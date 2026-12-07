#include "PluginApi.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace {
struct Morse {
    double unit = .075, elapsed = 0, energy = 0, peak = 0;
    unsigned samples = 0;
    bool keyed = false, wordDone = true;
    std::string symbol, text;

    void appendLetter() {
        // Binary tree of the international alphabet and digits. Left branch is a dot.
        constexpr std::string_view tree = "  ETIANMSURWDKGOHVF L PJBXCYZQ  54 3   2       16       7   8 90";
        unsigned pos = 1;
        for (char mark : symbol) pos = pos * 2 + (mark == '-');
        text += pos < tree.size() && tree[pos] != ' ' ? tree[pos] : '?';
        if (text.size() > 100) text.erase(0, text.size()-100);
        symbol.clear();
    }
    bool step(double amplitude, double dt) {
        peak = std::max(amplitude, peak * std::exp(-dt/1.5));
        const bool on = amplitude > std::max(.0001, peak * (keyed ? .26 : .42));
        if (on != keyed) {
            if (keyed && elapsed > .012) {
                const bool dash = elapsed > 2*unit;
                if (symbol.size() < 8) symbol += dash ? '-' : '.';
                unit = std::clamp(.8*unit + .2*(elapsed/(dash ? 3 : 1)), .025, .17);
                wordDone = false;
            }
            elapsed = 0; keyed = on;
        }
        elapsed += dt;
        if (!on && elapsed > 2.2*unit && !symbol.empty()) { appendLetter(); return true; }
        if (!on && elapsed > 5.5*unit && !wordDone) { text += ' '; wordDone = true; return true; }
        return false;
    }
};
void* create(const sdrx_host_api*) { return new Morse; }
void destroy(void* p) { delete static_cast<Morse*>(p); }
int process(void* p, const sdrx_channel_block* b, char* out, uint32_t size) {
    auto& rx = *static_cast<Morse*>(p);
    const auto chunk = static_cast<unsigned>(std::max(1., std::round(b->sample_rate * .004)));
    bool changed = false;
    for (uint32_t n = 0; n < b->frame_count; ++n) {
        double i = b->interleaved_iq[2*n], q = b->interleaved_iq[2*n+1];
        rx.energy += i*i + q*q;
        if (++rx.samples == chunk) {
            changed |= rx.step(std::sqrt(rx.energy/chunk), chunk/b->sample_rate);
            rx.samples = 0; rx.energy = 0;
        }
    }
    if (changed && size) std::snprintf(out, size, "%s", rx.text.c_str());
    return changed;
}
const sdrx_channel_decoder_desc decoder{sizeof(decoder), "Morse keying", "CW", create, destroy, process};
const sdrx_channel_decoder_desc* descriptor() { return &decoder; }
const sdrx_plugin_vtable api{sizeof(api), nullptr, nullptr, descriptor};
const sdrx_plugin_desc plugin{sizeof(plugin), 1, 1, 1, "sdrx.morse", "CW Morse Decoder", "1.0", "SDRX", SDRX_CAP_CHANNEL_DECODER, &api};
}
extern "C" SDRX_PLUGIN_API const sdrx_plugin_desc* sdrx_plugin_entry(uint32_t version, const sdrx_host_api*) {
    return version == SDRX_PLUGIN_ABI_VERSION ? &plugin : nullptr;
}
