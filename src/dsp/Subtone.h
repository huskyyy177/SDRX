#pragma once
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <complex>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace sdrx {
struct Subtone {
    double hz = 0;
    int code = -1;
    bool inverse = false;
    bool operator==(const Subtone&) const = default;
    static std::optional<Subtone> parse(std::string_view s) {
        if (s.empty() || s == "Off") return Subtone{};
        if (s.size()==5 && s[0]=='D' && (s[4]=='N' || s[4]=='I')) {
            int octal=0;
            for (auto c:s.substr(1,3)) { if (c<'0'||c>'7') return {}; octal=8*octal+c-'0'; }
            return Subtone{0,octal,s[4]=='I'};
        }
        double hz=0; auto [end,err]=std::from_chars(s.data(),s.data()+s.size(),hz);
        if (err!=std::errc{} || end!=s.data()+s.size() || !(hz>=60 && hz<=260)) return {};
        return Subtone{hz};
    }
};
// Analyze the discriminator before audio high-pass/de-emphasis. Fixed-size state across DSP blocks.
class SubtoneGate {
    static constexpr double clock=134.4*8;
    struct Lane { uint32_t bits=0; unsigned seen=0, since=24; };
    std::array<Lane,8> lanes_{};
    Subtone selection_;
    double rate_=0, alpha_=0, dcAlpha_=0, dc_=0, lp1_=0, lp2_=0, phase_=0, energy_=0;
    std::complex<double> osc_{1,0}, step_{1,0}, toneSum_{};
    unsigned ticks_=0, window_=0, hold_=0;
    uint32_t word_=0;
public:
    static uint32_t dcsWord(int code) {
        const unsigned data=0x800u | (code & 511u);
        unsigned parity=data;
        for (int i=0; i<12; ++i) parity=(parity ^ ((parity&1) ? 0xc75u : 0u)) >> 1;
        return (parity << 12) | data;
    }
    bool process(Subtone s, double rate, std::span<const float> samples) {
        if (s!=selection_ || rate!=rate_) {
            *this={}; selection_=s; rate_=rate;
            alpha_=1-std::exp(-6.283185307*260/rate); dcAlpha_=1-std::exp(-6.283185307*12/rate);
            step_=std::polar(1.,6.283185307*s.hz/clock); word_=dcsWord(s.code)^(s.inverse ? 0x7fffffu : 0u);
        }
        if (s.code<0 && s.hz==0) return true;
        for (float x:samples) {
            dc_+=dcAlpha_*(x-dc_); lp1_+=alpha_*(x-dc_-lp1_); lp2_+=alpha_*(lp1_-lp2_);
            phase_+=clock;
            if (phase_<rate) continue;
            phase_-=rate; if (hold_) --hold_;
            if (s.code<0) {
                toneSum_+=osc_*lp2_; osc_*=step_; energy_+=lp2_*lp2_;
                if (++window_==432) {
                    if (energy_>1e-9 && 2*std::norm(toneSum_)>.52*window_*energy_) hold_=540;
                    window_=0; toneSum_={}; energy_=0; osc_={1,0};
                }
            } else {
                auto& lane=lanes_[ticks_++ % 8];
                lane.bits=(lane.bits>>1) | (lp2_>0 ? 1u<<22 : 0);
                if (lane.seen<23) ++lane.seen;
                if (lane.since<24) ++lane.since;
                if (lane.seen==23 && std::popcount(lane.bits^word_)<=1) {
                    if (lane.since==23) hold_=420;
                    lane.since=0;
                }
            }
        }
        return hold_>0;
    }
};
} // namespace sdrx
