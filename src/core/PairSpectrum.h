// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/CoherentCapture.h"
#include <utility>

namespace sdrx {

struct PairBin {
    double primary=0,reference=0;
    std::complex<double> cross{}; // B times conjugate A
    double coherence() const;
};

// The two ports must belong to one captured RX stream. A separate splitter
// measurement can remove the stable path imbalance before phase steering.
struct PairSpectrum {
    static constexpr std::size_t size=1024;
    static constexpr double speed=299792458.;
    std::vector<PairBin> bins;
    unsigned windows=0,peak=0;
    int firstRx=-1,secondRx=-1;
    double rate=0,center=0,relativeGainDb=0;
    Coherence calibration;
    double frequency(unsigned index) const {return center+rate*(double(index)/size-.5);}
    // Relative propagation path to the second element. Positive angles
    // mean later arrival at B. Broadside is zero.
    bool unaliased(double meters) const;
    std::optional<double> direction(double meters) const;
    std::pair<double,double> beam(unsigned index,double meters,double angleDegrees) const;
    static PairSpectrum load(const QString& captureMeta,const QString& splitterMeta={});
};

} // namespace sdrx
