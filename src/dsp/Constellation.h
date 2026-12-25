// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Types.h"
#include <vector>

namespace sdrx {
// The numeric values also index the VSA selector. Keep the first six stable.
enum class VectorMode {
    Auto, Bpsk, Qpsk, Psk8, Qam16, Qam64, Qam256, Qam1024, Apsk16, Oqpsk, Fsk2, Fsk4, Gmsk
};
constexpr bool frequencyMode(VectorMode m) {return m>=VectorMode::Fsk2 && m<=VectorMode::Gmsk;}
constexpr bool carrierMode(VectorMode m) {return m>=VectorMode::Bpsk && m<=VectorMode::Apsk16;}

// Unit mean symbol energy for equiprobable data. Shared by the time-domain
// VSA, pilot-assisted OFDM slicer and known-sequence comparison.
struct Constellation {
    VectorMode mode;
    unsigned order=0, symmetry=0, side=0, width=0;
    double scale=1, rotation=0;
    std::vector<cf32> points;
    explicit Constellation(VectorMode mode);
    unsigned nearest(std::complex<double> sample) const;
    unsigned gray(unsigned index) const;
};
} // namespace sdrx
