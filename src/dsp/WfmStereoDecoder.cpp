#include "dsp/WfmStereoDecoder.h"
#include "core/Types.h"
#include <algorithm>
#include <cmath>

namespace sdrx {

WfmStereoDecoder::WfmStereoDecoder(double sampleRate)
    : sampleRate_(sampleRate), stereoCapable_(sampleRate >= 120000.0),
      sumResampler_(sampleRate, kAudioSampleRate, 15000.0),
      differenceResampler_(sampleRate, kAudioSampleRate, 15000.0) {
    confidenceAlpha_ = -std::expm1(-1.0 / (0.025 * sampleRate_));
    pilotAlpha_ = 1.0 - std::exp(-kTwoPi * 250.0 / sampleRate_);
    const double normalizedLoopFrequency = kTwoPi * 12.0 / sampleRate_;
    pllKp_ = 2.0 * 0.7071067811865476 * normalizedLoopFrequency;
    pllKi_ = normalizedLoopFrequency * normalizedLoopFrequency;
}

void WfmStereoDecoder::reset() {
    sumResampler_.reset();
    differenceResampler_.reset();
    phase_ = frequencyCorrection_ = 0.0;
    pilot1_ = pilot2_ = meanPilot_ = {};
    pilotPower_ = 0.0;
    lockSeconds_ = lossSeconds_ = blend_ = 0.0;
    locked_ = differenceActive_ = false;
    leftFilter_ = rightFilter_ = {};
}

void WfmStereoDecoder::process(const float* multiplex, std::size_t count,
                               std::vector<float>& interleaved, bool stereoEnabled,
                               bool deemphasis, double deemphasisUs, std::span<float> beforeDeemphasis) {
    interleaved.clear();
    if (!count) return;
    // The PLL is also the user's pilot indicator. Keep it locked in mono, but
    // let the L-R branch sleep after the existing release envelope fades out.
    const bool difference=stereoCapable_ && (stereoEnabled || blend_>1.e-6);
    if (difference) {
        if (!differenceActive_) differenceResampler_.alignSilenceTo(sumResampler_);
        difference_.resize(count);
    } else blend_=0;
    differenceActive_=difference;
    const double nominalStep = kTwoPi * 19000.0 / sampleRate_;
    const double maximumCorrection = kTwoPi * 40.0 / sampleRate_;
    const double dt = 1.0 / sampleRate_;
    const double blendAttack = 1.0 - std::exp(-dt / 0.08);
    const double blendRelease = 1.0 - std::exp(-dt / 0.02);
    if (stereoCapable_) {
        for (std::size_t i = 0; i < count; ++i) {
            const double sinPhase = std::sin(phase_), cosPhase = std::cos(phase_);
            pilot1_ = detail::smoothPair(detail::ChannelPair(sinPhase, cosPhase) * multiplex[i], pilot1_, pilotAlpha_);
            pilot2_ = detail::smoothPair(pilot1_, pilot2_, pilotAlpha_);
            const double amplitude = 2.0 * std::hypot(pilot2_.first(), pilot2_.second());
            const double error = std::atan2(pilot2_.second(), pilot2_.first());
            const bool pilotPresent = amplitude > 0.02 && amplitude < 0.25;
            // Coherent pilot power divided by total power in the pilot loop's
            // passband. Integrating both over 25 ms tolerates isolated phase
            // excursions while uncorrelated noise averages toward zero.
            meanPilot_ = detail::smoothPair(pilot2_, meanPilot_, confidenceAlpha_);
            pilotPower_ += confidenceAlpha_ * (pilot2_.dot(pilot2_) - pilotPower_);
            const double iMean=meanPilot_.first(), qMean=meanPilot_.second();
            const double coherentPower = meanPilot_.dot(meanPilot_);
            const double confidence=std::clamp(coherentPower/std::max(pilotPower_,1e-20),0.0,1.0);
            const bool coherent = coherentPower > 0.0001 && coherentPower < 0.015625 && iMean > 0 &&
                std::abs(qMean) < (locked_ ? 0.65 : 0.4)*iMean && confidence > (locked_ ? 0.48 : 0.68);
            if (coherent) { lockSeconds_ += dt; lossSeconds_ = 0.0; }
            else { lockSeconds_ = 0.0; lossSeconds_ += dt; }
            if (!locked_ && lockSeconds_ >= 0.06) locked_ = true;
            if (locked_ && lossSeconds_ >= 0.025) locked_ = false;
            const double target = stereoEnabled && locked_ ? std::clamp((confidence-0.48)/0.42,0.0,1.0) : 0.0;
            blend_ += (target > blend_ ? blendAttack : blendRelease) * (target - blend_);
            // The 38 kHz sine crosses zero with positive slope at every pilot
            // zero crossing (ITU-R BS.450/FCC 73.322 convention).
            if (difference) difference_[i] = static_cast<float>(multiplex[i] * 4.0 * sinPhase * cosPhase * blend_);
            if (pilotPresent) {
                frequencyCorrection_ = std::clamp(frequencyCorrection_ + pllKi_ * error,
                                                  -maximumCorrection, maximumCorrection);
                phase_ += nominalStep + frequencyCorrection_ + pllKp_ * error;
            } else {
                phase_ += nominalStep + frequencyCorrection_;
            }
            if (phase_ >= kTwoPi) phase_ -= kTwoPi;
        }
    }
    sumResampler_.process(multiplex,count,sumAudio_);
    if (difference) differenceResampler_.process(difference_.data(),count,differenceAudio_);
    interleaved.resize(sumAudio_.size() * 2);
    const double timeConstant = std::clamp(std::isfinite(deemphasisUs) ? deemphasisUs : 75.0, 1.0, 1000.0) * 1.0e-6;
    const double emphasisAlpha = 1.0 - std::exp(-1.0 / (kAudioSampleRate * timeConstant));
    const double dcPole = std::exp(-kTwoPi * 15.0 / kAudioSampleRate);
    const auto& kernels = detail::streamKernels();
    if (difference) kernels.matrix(sumAudio_.data(), differenceAudio_.data(), sumAudio_.size());
    if (beforeDeemphasis.size() >= interleaved.size() && !interleaved.empty())
        kernels.pack(sumAudio_.data(), difference ? differenceAudio_.data() : sumAudio_.data(),
                     beforeDeemphasis.data(), sumAudio_.size());
    if (!difference) {
        kernels.filter(sumAudio_.data(), sumAudio_.size(), leftFilter_, emphasisAlpha, true, deemphasis, dcPole);
        rightFilter_=leftFilter_;
        kernels.pack(sumAudio_.data(),sumAudio_.data(),interleaved.data(),sumAudio_.size());
        return;
    }
    kernels.filter(sumAudio_.data(), sumAudio_.size(), leftFilter_, emphasisAlpha, true, deemphasis, dcPole);
    kernels.filter(differenceAudio_.data(), differenceAudio_.size(), rightFilter_, emphasisAlpha, true, deemphasis, dcPole);
    kernels.pack(sumAudio_.data(), differenceAudio_.data(), interleaved.data(), sumAudio_.size());
}

} // namespace sdrx
