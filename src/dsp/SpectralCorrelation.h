// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Types.h"
#include <span>
#include <vector>

namespace sdrx {
struct ScfSettings {
    int bins=128;  // Hann window length and number of columns and rows
    int zoom=1;    // Fs / (bins * zoom), or 0 for a focused frequency-smoothed estimate
    double focusHz=0;
    bool valid() const noexcept;
    bool operator==(const ScfSettings&) const = default;
};

struct SpectralCorrelation {
    int bins=0, frames=0;
    double rate=0, binHz=0, alphaHz=0, rbwHz=0, firstAlphaHz=0;
    int frequencyAverages=0; // nonzero for one long FFT, smoothed over this many bins
    // Rows in increasing alpha, columns in increasing signed baseband frequency.
    // S(-alpha,f) = conj(S(alpha,f)). At alpha=0 this is the two-sided PSD.
    std::vector<cf32> density;      // FS²/Hz, phase referenced to sample zero
    std::vector<float> coherence;   // |S|²/(P+ P-), -1 when a side has no support
    double frequency(int column) const { return (column-bins/2)*binHz; }
    double alpha(int row) const { return firstAlphaHz+row*alphaHz; }
    bool contains(int row,int column) const noexcept;
    // Index of the largest off-axis density, or -1 for no usable pair.
    int peak=-1;
};

SpectralCorrelation estimateScf(std::span<const cf32> iq,double rate,ScfSettings settings={});
} // namespace sdrx
