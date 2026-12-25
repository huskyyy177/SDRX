// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsp/Constellation.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace sdrx {
Constellation::Constellation(VectorMode m):mode(m) {
    using Mode=VectorMode;
    switch (m) {
    case Mode::Bpsk: case Mode::Fsk2: case Mode::Gmsk: order=2; break;
    case Mode::Qpsk: case Mode::Oqpsk: case Mode::Fsk4: order=4; break;
    case Mode::Psk8: order=8; break;
    case Mode::Qam16: side=4; break;
    case Mode::Qam64: side=8; break;
    case Mode::Qam256: side=16; break;
    case Mode::Qam1024: side=32; break;
    case Mode::Apsk16: order=16; break;
    default: throw std::invalid_argument("Select a fixed constellation");
    }
    if (side) order=side*side;
    symmetry=side ? 4 : order;
    width=std::countr_zero(order);
    points.reserve(order);
    if (m==Mode::Apsk16) {
        // 4+12, one common DVB-S2 radius ratio. Labels follow ring order,
        // not a particular protocol's bit interleaver or coding profile.
        constexpr double gamma=2.85;
        scale=std::sqrt(4./(1.+3.*gamma*gamma));
        symmetry=12;
        rotation=kPi/12;
        for (unsigned i=0;i<order;++i)
            points.emplace_back(i<4 ? std::polar(scale,kPi/4+i*kPi/2) :
                                std::polar(gamma*scale,kPi/12+(i-4)*kPi/6));
    } else if (frequencyMode(m)) {
        scale=std::sqrt(3./(order*order-1));
        for (unsigned i=0;i<order;++i) points.emplace_back(float((2.*i+1-order)*scale),0.f);
    } else {
        scale=side ? std::sqrt(1.5/(order-1)) : 1.;
        rotation=(side || order==4) ? kPi/4 : 0;
        for (unsigned i=0;i<order;++i) {
            if (side) points.emplace_back(float((2.*(i/side)+1-side)*scale),float((2.*(i%side)+1-side)*scale));
            else points.emplace_back(std::polar(1.,rotation+i*kTwoPi/order));
        }
    }
}

unsigned Constellation::nearest(std::complex<double> z) const {
    auto axis=[this](double x,unsigned n) {
        return unsigned(std::clamp(std::floor((x/scale+n)*.5),0.,double(n-1)));
    };
    if (side) return axis(z.real(),side)*side+axis(z.imag(),side);
    if (frequencyMode(mode)) return axis(z.real(),order);
    auto phase=[&](double angle,unsigned n) {
        return unsigned(int(std::round((std::arg(z)-angle)*n/kTwoPi))+int(n))%n;
    };
    if (mode!=VectorMode::Apsk16) return phase(rotation,order);
    const auto inner=phase(kPi/4,4), outer=4+phase(rotation,12);
    return std::norm(z-std::complex<double>(points[inner]))<std::norm(z-std::complex<double>(points[outer]))
        ? inner : outer;
}

unsigned Constellation::gray(unsigned i) const {
    auto code=[](unsigned x){return x^(x>>1);};
    return side ? code(i/side)*side+code(i%side) : code(i);
}
} // namespace sdrx
