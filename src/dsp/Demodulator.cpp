#include "dsp/Demodulator.h"
#include "plugin/PluginManager.h"
#include "dsp/DspUtil.h"
#include "core/TuningLimits.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <string>

namespace sdrx {
namespace {
bool isSideband(DemodMode mode) { return mode == DemodMode::Usb || mode == DemodMode::Lsb; }
double sidebandShift(const DemodParams& p) {
    return ifCenterShift(demodModeName(p.mode), p.bandwidthHz);
}
std::size_t filterLength(double rate, double transition, std::size_t minimum = 31) {
    return std::clamp<std::size_t>(static_cast<std::size_t>(std::ceil(8.0 * rate / transition)) | 1u,
                                   minimum, 8191);
}
}

const char* demodModeName(DemodMode mode) {
    switch (mode) {
    case DemodMode::Nfm: return "NFM";
    case DemodMode::Am: return "AM";
    case DemodMode::Wfm: return "WFM";
    case DemodMode::Usb: return "USB";
    case DemodMode::Lsb: return "LSB";
    case DemodMode::Cw: return "CW";
    case DemodMode::Dsb: return "DSB";
    case DemodMode::Raw: return "RAW";
    case DemodMode::Plugin: return "PLUGIN";
    }
    return "NFM";
}

DemodMode demodModeFromString(std::string_view name) {
    std::string upper(name);
    std::transform(upper.begin(), upper.end(), upper.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    if (upper.starts_with("X-")) return DemodMode::Plugin;
    if (upper == "AM") return DemodMode::Am;
    if (upper == "WFM") return DemodMode::Wfm;
    if (upper == "USB") return DemodMode::Usb;
    if (upper == "LSB") return DemodMode::Lsb;
    if (upper == "CW") return DemodMode::Cw;
    if (upper == "DSB") return DemodMode::Dsb;
    if (upper == "RAW") return DemodMode::Raw;
    return DemodMode::Nfm;
}

Demodulator::Demodulator(double sourceSampleRate, DemodParams params)
    : sourceRate_(sourceSampleRate), pending_(params) {
    if (!std::isfinite(sourceRate_) || sourceRate_ < 1000.0) {
        throw std::invalid_argument("Demodulator source rate must be finite and at least 1 kSa/s");
    }
    configure(params);
}
Demodulator::~Demodulator() = default;
void Demodulator::setParams(const DemodParams& params) {
    std::lock_guard lock(mutex_);
    pending_ = params;
}
DemodParams Demodulator::params() const {
    std::lock_guard lock(mutex_);
    return pending_;
}
RdsSnapshot Demodulator::rdsStatus() const {
    std::lock_guard lock(metadataMutex_);
    return rdsSnapshot_;
}
SignalEstimate Demodulator::classification() const {
    std::lock_guard lock(metadataMutex_);
    return scanReading_.estimate;
}
Demodulator::ScanReading Demodulator::scanReading() const {
    std::lock_guard lock(metadataMutex_);
    return scanReading_;
}
void Demodulator::reset() {
    subtoneGate_ = {}; rfOpen_ = false;
    nco_.reset();
    audioBfo_.reset();
    for (auto& stage : decimators_) stage->reset();
    if (channelFilter_) channelFilter_->reset();
    if (resampler_) resampler_->reset();
    tapActive_ = false;
    if (rawQResampler_) rawQResampler_->reset();
    if (fmDiscriminator_) fmDiscriminator_->reset();
    if (stereoDecoder_) stereoDecoder_->reset();
    noiseBlanker_.reset();
    ifProcessor_.reset();
    probe_.reset();
    audioConditioner_.reset();
    audioLevelDb_.store(-180.0, std::memory_order_relaxed);
    amSync_.reset();
    if (rdsDecoder_) rdsDecoder_->reset();
    equalizer_.reset();
    classifier_.reset();
    {
        std::lock_guard lock(metadataMutex_);
        rdsSnapshot_ = {};
        scanReading_.tunedHz = 0;
        scanReading_.estimate = {};
    }
    audioFilterState_ = {};
    snrInput_.samples.clear();
    snrDb_.store(std::numeric_limits<double>::quiet_NaN(), std::memory_order_relaxed);
    squelchHoldSeconds_ = 0.0;
    gate_ = 0.0f;
    powerWindow_.interrupt();
    referencePowerDb_.store(-200.0f, std::memory_order_relaxed);
    channelPowerDb_.store(-200.0f, std::memory_order_relaxed);
    squelchOpen_.store(false, std::memory_order_relaxed);
    stereoLocked_.store(false, std::memory_order_relaxed);
    stereoBlend_.store(0.0, std::memory_order_relaxed);
}

void Demodulator::setSourceRate(double rate) {
    if (rate == sourceRate_) return;
    sourceRate_ = rate;
    configure(params());
    reset();
}

void Demodulator::configure(const DemodParams& params) {
    subtoneGate_ = {}; rfOpen_ = false;
    DemodParams p = params;
    p.cwShiftHz = std::clamp(std::isfinite(p.cwShiftHz) ? p.cwShiftHz : 700.0, 100.0, 3000.0);
    const double lower = minimumBandwidth(demodModeName(p.mode),sourceRate_);
    p.bandwidthHz = std::clamp(std::isfinite(p.bandwidthHz) ? p.bandwidthHz : 12500.0,
                               lower, maximumBandwidth(sourceRate_));
    const double targetRate = std::max(p.mode == DemodMode::Wfm ? 152000.0 : kAudioSampleRate,
        p.bandwidthHz * (p.mode == DemodMode::Wfm ? 1.25 : 2.2));
    nco_.setFrequency(sourceRate_, p.offsetHz + sidebandShift(p));
    decimators_.clear();
    double rate = sourceRate_;
    while (rate >= targetRate * 2.0) {
        const unsigned factor = std::min(8u, static_cast<unsigned>(std::floor(rate / targetRate)));
        const double outputRate = rate / factor;
        // Only aliases entering the eventual wanted channel need preserving.
        // This broad transition makes early stages short even at 10 MSa/s.
        const double transition = std::max(outputRate * 0.1, outputRate - p.bandwidthHz);
        decimators_.push_back(std::make_unique<ComplexDecimator>(
            designLowpass(filterLength(rate, transition), 0.5 / factor, WindowType::BlackmanHarris),
            factor));
        rate = outputRate;
    }
    channelRate_ = rate;
    const double cutoff = std::min(p.bandwidthHz * 0.5, channelRate_ * 0.45);
    const double transition = std::max(150.0, p.bandwidthHz * 0.3);
    channelFilter_ = std::make_unique<ComplexDecimator>(
        designLowpass(filterLength(channelRate_, transition), cutoff / channelRate_,
                      WindowType::BlackmanHarris), 1);
    const double audioCutoff = p.mode == DemodMode::Wfm ? 15000.0 : 0.0;
    if (!resampler_ || resampler_->inputRate() != channelRate_ || resamplerCutoff_ != audioCutoff) {
        resampler_ = std::make_unique<RationalResampler>(channelRate_, kAudioSampleRate, audioCutoff);
        // A shares coefficients and timing, never the main resampler's history.
        tapResampler_ = std::make_unique<RationalResampler>(*resampler_);
        resamplerCutoff_ = audioCutoff;
    }
    if (p.mode == DemodMode::Raw) {
        if (!rawQResampler_ || rawQResampler_->inputRate() != channelRate_)
            rawQResampler_ = std::make_unique<RationalResampler>(channelRate_, kAudioSampleRate);
    } else rawQResampler_.reset();
    const double deviation = p.mode == DemodMode::Wfm ? 75000.0 : 3000.0;
    if (p.mode == DemodMode::Nfm || p.mode == DemodMode::Wfm)
        fmDiscriminator_ = std::make_unique<FmDiscriminator>(channelRate_, deviation, !detail::firKernels().avx2);
    else
        fmDiscriminator_.reset();
    if (p.mode == DemodMode::Wfm) {
        stereoDecoder_ = std::make_unique<WfmStereoDecoder>(channelRate_);
        rdsDecoder_ = std::make_unique<RdsDecoder>(channelRate_);
    } else {
        stereoDecoder_.reset();
        rdsDecoder_.reset();
    }
    equalizer_.reset();
    classifier_.configure(channelRate_);
    deemphasisAlpha_ = static_cast<float>(1.0 - std::exp(-1.0 / (channelRate_
        * std::clamp(std::isfinite(p.deemphasisUs) ? p.deemphasisUs : 75.0, 1.0, 1000.0) * 1.0e-6)));
    dcPole_ = static_cast<float>(std::exp(-kTwoPi * 15.0 / channelRate_));
    audioBfo_.setFrequency(channelRate_, p.mode == DemodMode::Cw ? -p.cwShiftHz : -sidebandShift(p));
    amSync_.configure(channelRate_);
    noiseBlanker_.configure(sourceRate_, p.noiseBlankerThreshold, p.noiseBlankerPulseUs, p.noiseBlankerWindowMs);
    current_ = p;
    configured_ = true;
    reset();
}

void Demodulator::process(const cf32* input, std::size_t count, std::vector<float>& audio) {
    processInternal(input, count, audio, false, params());
}

void Demodulator::processStereo(const cf32* input, std::size_t count, std::vector<float>& audio) {
    processInternal(input, count, audio, true, params());
}

void Demodulator::processStereo(const cf32* input, std::size_t count, std::vector<float>& audio,
                                const DemodParams& requested, AudioTaps* taps) {
    processInternal(input, count, audio, true, requested, taps);
}
void Demodulator::processInternal(const cf32* input, std::size_t count, std::vector<float>& audio,
                                  bool stereo, DemodParams requested, AudioTaps* taps) {
    if (taps) {
        taps->valid = requested.mode != DemodMode::Raw;
        taps->samples = 0;
        taps->transitioning = false;
        taps->latency = requested.noiseReduction ? int(AudioConditioner::noiseReductionLatencyFrames()) : 0;
    }
    audio.clear();
    demodulated_.clear();
    channel_.clear(); // An empty subband or decimation stage produces no IF this call.
    if (count == 0) return;
    const double lower = minimumBandwidth(demodModeName(requested.mode),sourceRate_);
    requested.bandwidthHz = std::clamp(std::isfinite(requested.bandwidthHz) ? requested.bandwidthHz : 12500.0,
                                      lower, maximumBandwidth(sourceRate_));
    requested.cwShiftHz = std::clamp(std::isfinite(requested.cwShiftHz) ? requested.cwShiftHz : 700.0, 100.0, 3000.0);
    if (!configured_ || requested.mode != current_.mode || requested.pluginMode != current_.pluginMode || requested.bandwidthHz != current_.bandwidthHz) {
        configure(requested);
    } else if (requested.offsetHz != current_.offsetHz || requested.tunedHz != current_.tunedHz) {
        subtoneGate_ = {}; rfOpen_ = false;
        nco_.setFrequency(sourceRate_, requested.offsetHz + sidebandShift(current_));
        current_.offsetHz = requested.offsetHz;
        snrInput_.samples.clear();
        snrDb_.store(std::numeric_limits<double>::quiet_NaN(), std::memory_order_relaxed);
        squelchOpen_.store(false, std::memory_order_relaxed);
        squelchHoldSeconds_ = 0.0;
        probe_.reset();
        ifProcessor_.reset();
        amSync_.reset();
        if (stereoDecoder_) stereoDecoder_->reset();
        stereoLocked_.store(false, std::memory_order_relaxed);
        stereoBlend_.store(0.0, std::memory_order_relaxed);
        if (rdsDecoder_) rdsDecoder_->reset();
        equalizer_.reset();
        classifier_.reset();
        std::lock_guard lock(metadataMutex_);
        rdsSnapshot_ = {};
        scanReading_.tunedHz = 0;
        scanReading_.estimate = {};
    }
    if (requested.snrSquelch != current_.snrSquelch || requested.tunedHz != current_.tunedHz ||
        (requested.snrSquelch && !requested.squelchEnabled)) {
        snrInput_.samples.clear();
        snrDb_.store(std::numeric_limits<double>::quiet_NaN(), std::memory_order_relaxed);
        squelchOpen_.store(false, std::memory_order_relaxed);
        squelchHoldSeconds_ = 0.0;
    }
    current_.snrSquelch = requested.snrSquelch;
    current_.tunedHz = requested.tunedHz;
    current_.agc = requested.agc;
    current_.squelchDb = requested.squelchDb;
    current_.squelchEnabled = requested.squelchEnabled;
    if (requested.cwShiftHz != current_.cwShiftHz) {
        current_.cwShiftHz = requested.cwShiftHz;
        if (requested.mode == DemodMode::Cw) audioBfo_.setFrequency(channelRate_, -requested.cwShiftHz);
    }
    if (!(current_.antiFading || current_.lockCarrier) && (requested.antiFading || requested.lockCarrier))
        amSync_.reset();
    current_.antiFading = requested.antiFading;
    current_.lockCarrier = requested.lockCarrier;
    current_.stickyLock = requested.stickyLock;
    current_.deemphasis = requested.deemphasis;
    if (requested.rdsEnabled != current_.rdsEnabled) {
        if (rdsDecoder_) rdsDecoder_->reset();
        std::lock_guard lock(metadataMutex_);
        rdsSnapshot_ = {};
        current_.rdsEnabled = requested.rdsEnabled;
    }
    if (requested.deemphasisUs != current_.deemphasisUs) {
        current_.deemphasisUs = requested.deemphasisUs;
        deemphasisAlpha_ = static_cast<float>(1.0 - std::exp(-1.0 / (channelRate_
            * std::clamp(std::isfinite(requested.deemphasisUs) ? requested.deemphasisUs : 75.0, 1.0, 1000.0) * 1.0e-6)));
    }
    mixed_.resize(count);
    if (requested.noiseBlanker != current_.noiseBlanker) noiseBlanker_.reset();
    current_.noiseBlanker = requested.noiseBlanker;
    noiseBlanker_.configure(sourceRate_, requested.noiseBlankerThreshold,
        requested.noiseBlankerPulseUs, requested.noiseBlankerWindowMs);
    if (requested.noiseBlanker) {
        std::copy_n(input, count, mixed_.data());
        noiseBlanker_.process(mixed_.data(), mixed_.size());
        nco_.mixInPlace(mixed_.data(), count);
    } else {
        nco_.mix(input, mixed_.data(), count);
    }
    const bool wideAudio = requested.mode == DemodMode::Wfm;
    audioConditioner_.configure({requested.noiseReduction, requested.noiseReductionStrength,
        requested.notchEnabled, requested.notchHz, requested.notchWidthHz,
        requested.audioBlanker, requested.audioBlankerThresholdDb, requested.audioBlankerPulseUs, requested.audioBlankerWindowMs,
        requested.audioFilter,
        requested.audioHighpassHz > 0 ? requested.audioHighpassHz : (wideAudio ? 40.0 : 180.0),
        requested.audioLowpassHz > 0 ? requested.audioLowpassHz : (wideAudio ? 15000.0 : 3300.0),
        requested.agc, requested.agcThresholdDb, requested.agcDecayMs, requested.agcHang});
    const std::vector<cf32>* stageInput = &mixed_;
    for (std::size_t stage = 0; stage < decimators_.size(); ++stage) {
        auto& output = stage % 2 == 0 ? stageA_ : stageB_;
        decimators_[stage]->process(stageInput->data(), stageInput->size(), output);
        stageInput = &output;
        if (output.empty()) return;
    }
    const double shift = sidebandShift(requested);
    probe_.beginBlock({channelRate_, requested.tunedHz, requested.bandwidthHz, shift, static_cast<int>(requested.mode)});
    probe_.complex(ProbeTap::InputIf, stageInput->data(), stageInput->size());
    if (requested.squelchEnabled && requested.snrSquelch) {
        snrInput_.format.bandwidth = requested.bandwidthHz;
        auto measure = [&](std::span<const cf32> window) {
            const auto estimate = snrTransform_.measure(window, channelRate_, snrInput_.format, ProbeTap::InputIf);
            snrDb_.store(estimate.snrValid ? estimate.snrDb : std::numeric_limits<double>::quiet_NaN(), std::memory_order_relaxed);
        };
        const auto& samples = *stageInput;
        for (std::size_t i = 0; i < samples.size();) {
            if (snrInput_.samples.empty() && samples.size() - i >= snrWindow) {
                measure(std::span(samples).subspan(i, snrWindow));
                i += snrWindow;
                continue;
            }
            snrInput_.samples.reserve(snrWindow);
            const auto n = std::min(snrWindow - snrInput_.samples.size(), samples.size() - i);
            snrInput_.samples.insert(snrInput_.samples.end(), samples.data() + i, samples.data() + i + n);
            i += n;
            if (snrInput_.samples.size() == snrWindow) {
                measure(snrInput_.samples);
                snrInput_.samples.clear();
            }
        }
    }
    channelFilter_->process(stageInput->data(), stageInput->size(), channel_);
    if (channel_.empty()) return;
    const auto channelDb = [&] { return powerToDb(detail::streamKernels().energy(channel_.data(),channel_.size()) / channel_.size()); };
    const double inputPowerDb = channelDb();
    powerWindow_.consume(channel_,channelRate_);
    referencePowerDb_.store(static_cast<float>(inputPowerDb), std::memory_order_relaxed);
    probe_.complex(ProbeTap::FilteredIf, channel_.data(), channel_.size());
    if (requested.ifSettings.enabled()) {
        const auto mode = requested.mode == DemodMode::Am || requested.mode == DemodMode::Dsb ? CochannelMode::Am
            : requested.mode == DemodMode::Nfm || requested.mode == DemodMode::Wfm ? CochannelMode::Fm : CochannelMode::None;
        ifProcessor_.configure(requested.ifSettings, channelRate_, requested.tunedHz, shift, mode);
        ifProcessor_.process(channel_.data(), channel_.size());
    } else if (current_.ifSettings.enabled()) ifProcessor_.reset();
    current_.ifSettings = requested.ifSettings;
    if (requested.multipath != current_.multipath) equalizer_.reset();
    current_.multipath = requested.multipath;
    if (requested.multipath && (requested.mode == DemodMode::Wfm || requested.mode == DemodMode::Nfm))
        equalizer_.process(channel_.data(), channel_.size());
    const bool custom=requested.mode==DemodMode::Plugin;
    if (custom) demodulated_.assign(channel_.size(),0.f);
    if (pluginHost_ && (custom || pluginHost_->hasIfProcessors())) {
        auto* iq=reinterpret_cast<float*>(channel_.data());
        const char* mode=custom ? requested.pluginMode.c_str() : demodModeName(requested.mode);
        sdrx_channel_block block{sizeof(sdrx_channel_block),channelId_,mode,channelRate_,requested.tunedHz,requested.bandwidthHz,iq,static_cast<unsigned>(channel_.size())};
        const bool valid=pluginHost_->processDsp(block,iq,custom ? demodulated_.data() : nullptr);
        if (custom && !valid) std::fill(demodulated_.begin(),demodulated_.end(),0.f);
    }
    probe_.complex(ProbeTap::ProcessedIf, channel_.data(), channel_.size());
    probe_.fine(channel_.data(), channel_.size());
    classifier_.process(channel_.data(), channel_.size());


    const double powerDb = requested.ifSettings.enabled() || requested.multipath ? channelDb() : inputPowerDb;
    channelPowerDb_.store(static_cast<float>(powerDb), std::memory_order_relaxed);
    const double seconds = static_cast<double>(channel_.size()) / channelRate_;
    bool open = rfOpen_;
    const double threshold = requested.snrSquelch ? requested.snrThresholdDb : requested.squelchDb;
    const double measured = requested.snrSquelch ? squelchSnrDb() : powerDb;
    const bool bypass = !requested.squelchEnabled || (!requested.snrSquelch && threshold <= -139.5);
    if (bypass || measured >= threshold - (open ? 3.0 : 0.0)) {
        open = true;
        squelchHoldSeconds_ = 0.120;
    } else if (open) {
        squelchHoldSeconds_ -= seconds;
        if (squelchHoldSeconds_ <= 0.0) open = false;
    }
    rfOpen_ = open;
    demodulated_.resize(channel_.size());
    const bool fm = requested.mode == DemodMode::Nfm || requested.mode == DemodMode::Wfm;
    if (fm) fmDiscriminator_->process(channel_.data(), channel_.size(), demodulated_.data());
    if (requested.mode == DemodMode::Nfm) open = subtoneGate_.process(requested.subtone,channelRate_,demodulated_) && open;
    squelchOpen_.store(open, std::memory_order_relaxed);
    {
        std::lock_guard lock(metadataMutex_);
        ++scanReading_.sequence;
        scanReading_.tunedHz = requested.tunedHz;
        scanReading_.open = open;
        scanReading_.estimate = classifier_.estimate();
    }
    const float target = open ? 1.0f : 0.0f;
    const auto finishAudio = [&] {
        const unsigned channels = stereo ? 2 : 1;
        const auto frames = audio.size()/channels;
        if (taps) {
            taps->valid &= taps->fits(audio.size());
            taps->samples = audio.size();
            taps->transitioning = audioConditioner_.transitioning();
        }
        audioConditioner_.process(audio.data(), frames, channels,
            taps && taps->valid && !taps->filtered.empty() ? taps->filtered.data() : nullptr);
        if (taps && taps->valid && !taps->gain.empty())
            std::copy(audio.begin(), audio.end(), taps->gain.begin());
        audioLevelDb_.store(audioConditioner_.levelDb(), std::memory_order_relaxed);
        probe_.real(ProbeTap::Audio, audio.data(), frames, channels);
    };
    if (requested.mode == DemodMode::Wfm) {
        probe_.real(ProbeTap::Mpx, demodulated_.data(), demodulated_.size(), 1);
        if (requested.rdsEnabled && rdsDecoder_) {
            rdsDecoder_->process(demodulated_.data(), demodulated_.size());
            std::lock_guard lock(metadataMutex_);
            rdsSnapshot_ = rdsDecoder_->snapshot();
            rdsSnapshot_.tunedHz = requested.tunedHz;
        }
        // Decode the untouched multiplex first. Applying de-emphasis before
        // stereo separation would attenuate/phase-shift its pilot and L-R band.
        stereoDecoder_->process(demodulated_.data(), demodulated_.size(), stereoAudio_,
            requested.wfmStereo, requested.deemphasis, requested.deemphasisUs,
            taps ? taps->demodulated : std::span<float>{});
        stereoLocked_.store(stereoDecoder_->locked(), std::memory_order_relaxed);
        stereoBlend_.store(stereoDecoder_->blend(), std::memory_order_relaxed);
        const float audioGateCoefficient = static_cast<float>(1.0 - std::exp(-1.0 /
            (kAudioSampleRate * (open ? 0.005 : 0.030))));
        audio.resize(stereo ? stereoAudio_.size() : stereoAudio_.size() / 2);
        detail::streamKernels().gate(stereoAudio_.data(), audio.data(), stereoAudio_.size()/2,
            stereo ? detail::GateLayout::Stereo : detail::GateLayout::Fold, gate_, target, 1.0-audioGateCoefficient);
        finishAudio();
        return;
    }
    const float gateCoefficient = static_cast<float>(1.0 - std::exp(-1.0 /
        (channelRate_ * (open ? 0.005 : 0.030))));
    if (requested.mode == DemodMode::Raw) {
        rawQ_.resize(channel_.size());
        const auto& kernels = detail::streamKernels();
        kernels.detect(channel_.data(), demodulated_.data(), rawQ_.data(), channel_.size(), detail::Detector::Iq, 1.0f);
        double qGate = gate_;
        kernels.gate(demodulated_.data(), demodulated_.data(), channel_.size(), detail::GateLayout::Mono, gate_, target, 1.0-gateCoefficient);
        kernels.gate(rawQ_.data(), rawQ_.data(), channel_.size(), detail::GateLayout::Mono, qGate, target, 1.0-gateCoefficient);
        resampler_->process(demodulated_.data(), demodulated_.size(), monoAudio_);
        rawQResampler_->process(rawQ_.data(), rawQ_.size(), rawQAudio_);
        if (stereo) {
            audio.resize(monoAudio_.size() * 2);
            detail::streamKernels().pack(monoAudio_.data(), rawQAudio_.data(), audio.data(), monoAudio_.size());
        } else audio = monoAudio_;
        // RAW preserves the complex baseband: no DC blocker, de-emphasis,
        // mono duplication, or audio effects that alter I/Q independently.
        return;
    }
    const auto& kernels = detail::streamKernels();
    if (requested.mode == DemodMode::Am && (requested.lockCarrier || requested.antiFading)) {
        for (std::size_t i = 0; i < channel_.size(); ++i)
            demodulated_[i] = 2.2f * amSync_.process(channel_[i], requested.antiFading, requested.stickyLock);
    } else if (!fm && !custom) {
        const bool am = requested.mode == DemodMode::Am;
        const cf32* detectorInput = channel_.data();
        if (isSideband(requested.mode) || requested.mode == DemodMode::Cw) {
            // Reuse the full-rate workspace. Keep processedIf() at the same
            // center frequency as the IF probe and the native decoder metadata.
            audioBfo_.mix(channel_.data(), mixed_.data(), channel_.size());
            detectorInput = mixed_.data();
        }
        kernels.detect(detectorInput, demodulated_.data(), nullptr, channel_.size(),
                       am ? detail::Detector::Envelope : detail::Detector::Real, am ? 2.2f : 2.0f);
    }
    if (taps && !taps->demodulated.empty()) {
        if (!tapActive_) tapResampler_->alignSilenceTo(*resampler_);
        tapActive_ = true;
        tapResampler_->process(demodulated_.data(), demodulated_.size(), tapAudio_);
        if (2*tapAudio_.size() <= taps->demodulated.size())
            kernels.pack(tapAudio_.data(), tapAudio_.data(), taps->demodulated.data(), tapAudio_.size());
        else taps->valid = false;
    } else tapActive_ = false;
    const bool emphasize = fm && requested.deemphasis;
    kernels.filter(demodulated_.data(), channel_.size(), audioFilterState_, deemphasisAlpha_, emphasize, emphasize, dcPole_);
    kernels.gate(demodulated_.data(), demodulated_.data(), channel_.size(), detail::GateLayout::Mono, gate_, target, 1.0-gateCoefficient);
    if (stereo) {
        resampler_->process(demodulated_.data(), demodulated_.size(), monoAudio_);
        audio.resize(monoAudio_.size() * 2);
        kernels.pack(monoAudio_.data(), monoAudio_.data(), audio.data(), monoAudio_.size());
    } else {
        resampler_->process(demodulated_.data(), demodulated_.size(), audio);
    }
    if (tapActive_ && tapAudio_.size()*2 != audio.size()) taps->valid = false;
    finishAudio();
}

} // namespace sdrx
