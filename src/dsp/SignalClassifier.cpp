#include "dsp/SignalClassifier.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace sdrx {

const char* signalKindName(SignalKind kind) {
    switch (kind) {
    case SignalKind::Fsk2: return "2-FSK";
    case SignalKind::Bpsk: return "BPSK";
    case SignalKind::Psk8: return "8-PSK";
    case SignalKind::Qam16: return "16-QAM";
    case SignalKind::Qpsk: return "QPSK";
    case SignalKind::Am: return "AM";
    case SignalKind::Fm: return "FM";
    case SignalKind::Cw: return "CW";
    default: return "Unknown";
    }
}

SignalClassifier::SignalClassifier(double sampleRate) {
    for (std::size_t i = 0; i < kSize; ++i)
        window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(i) / (kSize - 1)));
    configure(sampleRate);
}

void SignalClassifier::configure(double sampleRate) {
    if (!std::isfinite(sampleRate) || sampleRate < 1000.0 || sampleRate > 100.0e6)
        throw std::invalid_argument("Signal classifier requires a sample rate between 1 kSa/s and 100 MSa/s");
    sampleRate_ = sampleRate;
    hop_ = std::max(kSize, static_cast<std::size_t>(std::ceil(sampleRate_ * 0.25)));
    reset();
}

void SignalClassifier::reset() {
    fill_ = 0;
    skip_ = 0;
    estimate_ = {};
}

void SignalClassifier::process(const cf32* input, std::size_t count) {
    if (count == 0) return;
    if (input == nullptr) throw std::invalid_argument("Signal classifier input must not be null");
    std::size_t offset = 0;
    while (offset < count) {
        if (skip_ != 0) {
            const auto skipped = std::min(skip_, count - offset);
            skip_ -= skipped;
            offset += skipped;
            continue;
        }
        const cf32 sample = input[offset++];
        if (!std::isfinite(sample.real()) || !std::isfinite(sample.imag())) {
            reset();
            continue;
        }
        samples_[fill_++] = sample;
        if (fill_ == kSize) {
            analyze();
            fill_ = 0;
            skip_ = hop_ - kSize;
        }
    }
}

void SignalClassifier::analyze() {
    SignalEstimate result;
    result.ready = true;
    double sumAmplitude = 0.0, sumPower = 0.0;
    for (std::size_t i = 0; i < kSize; ++i) {
        const double real = samples_[i].real(), imag = samples_[i].imag();
        const double power = real * real + imag * imag;
        magnitudes_[i] = std::sqrt(power);
        sumAmplitude += magnitudes_[i];
        sumPower += power;
    }
    const double meanAmplitude = sumAmplitude / kSize;
    const double meanPower = sumPower / kSize;
    if (!std::isfinite(meanPower) || meanPower < 1.0e-12 || meanAmplitude < 1.0e-9) {
        estimate_ = result;
        return;
    }
    result.amplitudeVariation = std::sqrt(std::max(0.0, meanPower - meanAmplitude * meanAmplitude)) / meanAmplitude;

    // The circular mean removes residual tuning offset without a phase-wrap
    // discontinuity. Ignore deep envelope nulls where phase is undefined.
    double phaseSin = 0.0, phaseCos = 0.0;
    std::size_t phaseCount = 0;
    const double phaseFloor = meanAmplitude * 0.04;
    for (std::size_t i = 1; i < kSize; ++i) {
        if (magnitudes_[i] < phaseFloor || magnitudes_[i - 1] < phaseFloor) {
            frequencies_[i] = std::numeric_limits<double>::quiet_NaN();
            continue;
        }
        const auto product = std::complex<double>(samples_[i].real(), samples_[i].imag())
                           * std::conj(std::complex<double>(samples_[i - 1].real(), samples_[i - 1].imag()));
        const double angle = std::atan2(product.imag(), product.real());
        frequencies_[i] = angle;
        phaseSin += std::sin(angle);
        phaseCos += std::cos(angle);
        ++phaseCount;
    }
    if (phaseCount < kSize * 3 / 4) {
        estimate_ = result;
        return;
    }
    const double phaseMean = std::atan2(phaseSin, phaseCos);
    double phaseVariance = 0.0, differencePower = 0.0;
    std::size_t differenceCount = 0;
    double previous = std::numeric_limits<double>::quiet_NaN();
    for (std::size_t i = 1; i < kSize; ++i) {
        if (!std::isfinite(frequencies_[i])) { previous = frequencies_[i]; continue; }
        const double residual = std::remainder(frequencies_[i] - phaseMean, kTwoPi);
        phaseVariance += residual * residual;
        if (std::isfinite(previous)) {
            const double difference = std::remainder(residual - previous, kTwoPi);
            differencePower += difference * difference;
            ++differenceCount;
        }
        previous = residual;
    }
    phaseVariance /= static_cast<double>(phaseCount);
    result.frequencyVariationHz = std::sqrt(phaseVariance) * sampleRate_ / kTwoPi;
    const double phaseRoughness = differenceCount > 0 && phaseVariance > 1.0e-16
        ? differencePower / (static_cast<double>(differenceCount) * 2.0 * phaseVariance) : 0.0;

    for (std::size_t i = 0; i < kSize; ++i) spectrum_[i] = samples_[i] * window_[i];
    fft_.forward(spectrum_.data());
    double spectralPower = 0.0, peakPower = 0.0;
    for (std::size_t i = 0; i < kSize; ++i) {
        const double real = spectrum_[i].real(), imag = spectrum_[i].imag();
        powers_[i] = real * real + imag * imag;
        spectralPower += powers_[i];
        peakPower = std::max(peakPower, powers_[i]);
    }
    if (!std::isfinite(spectralPower) || spectralPower <= 0.0) {
        estimate_ = result;
        return;
    }
    // Shortest circular interval containing 99% of this window's energy.
    // Circular indexing also handles a carrier near the Nyquist boundary.
    const double target = spectralPower * 0.99;
    double intervalPower = 0.0;
    std::size_t end = 0, narrowest = kSize;
    for (std::size_t start = 0; start < kSize; ++start) {
        while (end < start + kSize && intervalPower < target) {
            intervalPower += powers_[end % kSize];
            ++end;
        }
        if (intervalPower >= target) narrowest = std::min(narrowest, end - start);
        intervalPower -= powers_[start];
    }
    const double binHz = sampleRate_ / kSize;
    result.occupiedBandwidthHz = static_cast<double>(narrowest) * binHz;

    // Very short observations and spectrum-filling signals do not support a
    // useful analogue-mode suggestion. This is deliberately conservative at
    // high channel rates; the displayed bandwidth still describes the window.
    if (static_cast<double>(kSize) / sampleRate_ < 0.008 || narrowest > kSize * 4 / 5) {
        estimate_ = result;
        return;
    }
    const double phaseQuietHz = std::max(2.0, binHz * 0.15);
    const double peakFraction = peakPower / spectralPower;
    // Remove the carrier estimate using the Mth phase moment of neighbouring
    // samples. For PSK all M phase states collapse onto the same direction.
    // Require transitions as well, to distinguish a PSK constellation from CW.
    if (result.amplitudeVariation < 0.18 && narrowest > 6) {
        for (int order : {2, 4, 8}) {
            std::complex<double> step{}, moment{};
            for (std::size_t i = 1; i < kSize; ++i) if (std::isfinite(frequencies_[i]))
                step += std::polar(1.0, order * frequencies_[i]);
            if (std::abs(step) < phaseCount * 0.75) continue;
            const double drift = std::arg(step) / order;
            unsigned jumps = 0;
            for (std::size_t i = 0; i < kSize; ++i) {
                if (magnitudes_[i] <= phaseFloor) continue;
                moment += std::polar(1.0, order * (std::arg(samples_[i]) - i * drift));
                if (i && std::abs(std::remainder(frequencies_[i] - drift, kTwoPi)) > kPi / order) ++jumps;
            }
            const double coherence = std::abs(moment) / kSize;
            if (coherence > 0.76 && jumps >= 8 && jumps < kSize / 3) {
                result.kind = order == 2 ? SignalKind::Bpsk : order == 4 ? SignalKind::Qpsk : SignalKind::Psk8;
                result.confidence = coherence; estimate_ = result; return;
            }
        }
    }
    // Square 16-QAM has three equiprobable-symbol energy rings with ratios 1:5:9.
    // Confirm the square constellation with its fourth moment and nearest-symbol EVM.
    if (result.amplitudeVariation > 0.20 && result.amplitudeVariation < 0.42 && narrowest > 6) {
        std::complex<double> step{};
        for (std::size_t i=1; i<kSize; ++i) if (std::isfinite(frequencies_[i]) && std::abs(frequencies_[i]-phaseMean)<0.10)
            step += std::polar(1., frequencies_[i]);
        if (std::abs(step) > kSize/3) {
            const double drift = std::arg(step), scale = std::sqrt(meanPower / 10.0);
            std::complex<double> moment{};
            for (std::size_t i=0; i<kSize; ++i) moment += std::pow(std::complex<double>(samples_[i])*std::polar(1.,-static_cast<double>(i)*drift)/scale,4);
            const double phase = std::arg(-moment)/4;
            std::array<unsigned,16> cells{}; double error = 0;
            for (std::size_t i=0; i<kSize; ++i) {
                const auto z = std::complex<double>(samples_[i])*std::polar(1.,-phase-static_cast<double>(i)*drift)/scale;
                const int x=std::clamp(int(std::lround((z.real()+3)/2)),0,3), y=std::clamp(int(std::lround((z.imag()+3)/2)),0,3);
                ++cells[x*4+y]; error += std::norm(z-std::complex<double>(2*x-3,2*y-3));
            }
            const double evm = std::sqrt(error/(10*kSize));
            if (evm < .17 && *std::min_element(cells.begin(),cells.end()) > kSize/100) {
                result.kind=SignalKind::Qam16; result.confidence=1-evm; estimate_=result; return;
            }
        }
    }
    // Binary FSK has two populated frequency plateaus. Their within-cluster
    // variance and dwell transitions discriminate it from smooth analogue FM.
    if (result.amplitudeVariation < 0.15 && phaseVariance > 1e-5 && phaseRoughness < 0.3) {
        double sum[2]{}, squares[2]{}; unsigned members[2]{}, changes = 0; int prev = -1;
        for (std::size_t i = 1; i < kSize; ++i) if (std::isfinite(frequencies_[i])) {
            const double x = std::remainder(frequencies_[i] - phaseMean, kTwoPi);
            const int side = x > 0; sum[side] += x; squares[side] += x*x; ++members[side];
            if (prev >= 0 && side != prev) ++changes;
            prev = side;
        }
        if (std::min(members[0], members[1]) > phaseCount / 8 && changes >= 6) {
            const double within = (squares[0]+squares[1] - sum[0]*sum[0]/members[0] - sum[1]*sum[1]/members[1]) / phaseCount;
            if (within < 0.04 * phaseVariance) {
                result.kind = SignalKind::Fsk2; result.confidence = std::clamp(1.0 - within / phaseVariance, 0.0, 1.0);
                estimate_ = result; return;
            }
        }
    }
    if (result.amplitudeVariation < 0.08 && result.frequencyVariationHz < phaseQuietHz
        && narrowest <= 6 && peakFraction > 0.25) {
        result.kind = SignalKind::Cw;
        result.confidence = std::clamp(0.85 - result.amplitudeVariation * 2.0, 0.55, 0.85);
    } else if (result.amplitudeVariation >= 0.08 && result.amplitudeVariation <= 0.85
               && result.frequencyVariationHz < phaseQuietHz * 2.0 && peakFraction > 0.12) {
        result.kind = SignalKind::Am;
        result.confidence = std::clamp(0.55 + result.amplitudeVariation * 0.5, 0.55, 0.85);
    } else if (result.amplitudeVariation < 0.12 && result.frequencyVariationHz >= std::max(15.0, binHz)
               && phaseVariance < 1.0 && phaseRoughness < 0.2 && narrowest >= 5) {
        result.kind = SignalKind::Fm;
        result.confidence = std::clamp(0.82 - result.amplitudeVariation - phaseRoughness, 0.5, 0.82);
    }
    estimate_ = result;
}

} // namespace sdrx
