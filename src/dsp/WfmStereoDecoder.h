#pragma once

#include "dsp/StreamKernels.h"
#include "dsp/ChannelPair.h"
#include "dsp/Resampler.h"
#include <cstddef>
#include <span>
#include <vector>

namespace sdrx {

// FM multiplex decoder: a type-II pilot PLL recovers 19 kHz; its doubled
// phase supplies the suppressed 38 kHz carrier. Both audio branches receive
// identical 15 kHz low-pass/resampling and de-emphasis after separation.
class WfmStereoDecoder {
public:
    explicit WfmStereoDecoder(double sampleRate);
    void process(const float* multiplex, std::size_t count, std::vector<float>& interleaved,
                 bool stereoEnabled = true, bool deemphasis = true, double deemphasisUs = 75.0,
                 std::span<float> beforeDeemphasis = {});
    void reset();
    bool locked() const { return locked_; }
    double blend() const { return blend_; }
    bool processingDifference() const { return differenceActive_; }

private:
    double sampleRate_;
    bool stereoCapable_;
    RationalResampler sumResampler_, differenceResampler_;
    std::vector<float> difference_, sumAudio_, differenceAudio_;
    double phase_ = 0.0, frequencyCorrection_ = 0.0;
    detail::ChannelPair pilot1_, pilot2_, meanPilot_;
    double pilotPower_ = 0.0, confidenceAlpha_ = 0.0;
    double pilotAlpha_ = 0.0, pllKp_ = 0.0, pllKi_ = 0.0;
    double lockSeconds_ = 0.0, lossSeconds_ = 0.0;
    double blend_ = 0.0;
    bool locked_ = false, differenceActive_ = false;
    detail::AudioState leftFilter_, rightFilter_;
};

} // namespace sdrx
