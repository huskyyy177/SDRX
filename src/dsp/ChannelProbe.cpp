#include "dsp/ChannelProbe.h"
#include "dsp/StreamKernels.h"
#include "dsp/DspUtil.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace sdrx {
void ChannelProbe::request(unsigned mask, ProbeTap integrate, ZoomSettings zoom) {
    const unsigned options = mask | (static_cast<unsigned>(integrate) << 16);
    std::lock_guard lock(mutex_);
    auto old = request_.load(std::memory_order_relaxed);
    if ((old & 0xffffff) == options && (!(mask & tapBit(ProbeTap::Zoom)) || zoom.samePassband(requestedZoom_))) return;
    requestedZoom_=zoom;
    for (auto& c : captures_) c.ready = {};
    request_.store(((old + 0x1000000) & ~std::uint64_t{0xffffff}) | options, std::memory_order_release);
}
ProbeReading ChannelProbe::take(ProbeTap tap) {
    std::lock_guard lock(mutex_);
    return std::exchange(captures_[static_cast<unsigned>(tap)].ready, {});
}
void ChannelProbe::reset() {
    std::lock_guard lock(mutex_);
    ++streamGeneration_;
    for (auto& c : captures_) { c.partial.clear(); c.skip = 0; c.cursor = 0; c.ready = {}; }
    zoom_.reset();
    fineRate_ = 0;
    decimators_.clear();
    active_ = 0;
}
void ChannelProbe::beginBlock(ProbeFormat format) {
    const auto request = request_.load(std::memory_order_acquire);
    if (!(request & 65535)) { active_ = 0; return; }
    if (request != applied_ || !active_ || format_ != format) {
        reset();
        applied_ = request;
        active_ = request & 65535;
        format_ = format;
        if (wants(ProbeTap::Zoom)) {
            ZoomSettings settings;
            { std::lock_guard lock(mutex_); settings=requestedZoom_; }
            zoom_.emplace(format.rate,format.shift,settings);
        }
        if (wants(ProbeTap::Fine)) {
            fineRate_ = format.rate;
            fineMixer_.setFrequency(fineRate_, -format.shift);
            fineMixer_.reset();
            while (fineRate_ >= 256.0) {
                const unsigned factor = std::min(8u, static_cast<unsigned>(fineRate_ / 128));
                decimators_.emplace_back(designLowpass(16 * factor + 1, 0.43 / factor), factor);
                fineRate_ /= factor;
            }
        }
    }
}
template<class Sample>
void ChannelProbe::collect(ProbeTap tap, std::size_t count, double rate, Sample sample) {
    if (!wants(tap) || !count) return;
    const auto size = tap == ProbeTap::Fine ? fineSize : tap == ProbeTap::Vector ? vectorSize :
        tap == ProbeTap::Ofdm ? ofdmSize : tap == ProbeTap::Zoom ? zoom_->parameters().size : fftSize;
    if (!size) return;
    auto& capture = captures_[static_cast<unsigned>(tap)];
    const bool integrate = ((applied_ >> 16) & 255) == static_cast<unsigned>(tap);
    const auto start=capture.cursor;
    capture.cursor+=count;
    double energy = 0.0;
    if (integrate) for (std::size_t i = 0; i < count; ++i) energy += std::norm(sample(i));
    auto stamp = [&](ProbeReading& ready) {
        ready.format = format_;
        ready.generation = streamGeneration_;
        ready.rate = rate;
    };
    for (std::size_t i = 0; i < count;) {
        const auto skipped = std::min(count - i, capture.skip);
        capture.skip -= skipped;
        i += skipped;
        if (i == count) break;
        const auto take = std::min(count - i, size - capture.partial.size());
        capture.partial.reserve(size);
        for (auto end = i + take; i < end; ++i) capture.partial.push_back(sample(i));
        if (capture.partial.size() != size) continue;
        std::lock_guard lock(mutex_);
        if (applied_ != request_.load(std::memory_order_relaxed)) return;
        stamp(capture.ready);
        capture.ready.end=start+i;
        capture.ready.samples.swap(capture.partial);
        capture.partial.clear();
        const double hop = rate / (tap == ProbeTap::Ofdm ? 2. : tap == ProbeTap::Vector ? 4. : 10.);
        if (tap==ProbeTap::Zoom && hop<size) {
            const auto step=std::max(size/2,std::size_t(hop));
            capture.partial.assign(capture.ready.samples.begin()+step,capture.ready.samples.end());
        } else capture.skip = static_cast<std::size_t>(std::max(0.0, hop - size));
    }
    if (integrate) {
        std::lock_guard lock(mutex_);
        if (applied_ == request_.load(std::memory_order_relaxed)) {
            stamp(capture.ready);
            capture.ready.energy += energy;
            capture.ready.count += count;
        }
    }
}
void ChannelProbe::complex(ProbeTap tap, const cf32* data, std::size_t count) {
    if (tap==ProbeTap::InputIf && wants(ProbeTap::Zoom)) {
        const auto narrow=zoom_->process({data,count});
        collect(ProbeTap::Zoom,narrow.size(),zoom_->parameters().rate,[&](std::size_t i) { return narrow[i]; });
    }
    if (tap==ProbeTap::FilteredIf && wants(ProbeTap::Vector))
        collect(ProbeTap::Vector,count,format_.rate,[&](std::size_t i) { return data[i]; });
    if (tap==ProbeTap::FilteredIf && wants(ProbeTap::Ofdm))
        collect(ProbeTap::Ofdm,count,format_.rate,[&](std::size_t i) { return data[i]; });
    collect(tap, count, format_.rate, [&](std::size_t i) { return data[i]; });
}
void ChannelProbe::real(ProbeTap tap, const float* data, std::size_t count, unsigned channels) {
    collect(tap, count, tap == ProbeTap::Audio ? kAudioSampleRate : format_.rate, [&](std::size_t i) {
        return cf32(channels == 2 ? (data[2*i] + data[2*i+1]) * 0.5f : data[i]);
    });
}
void ChannelProbe::fine(const cf32* data, std::size_t count) {
    if (!wants(ProbeTap::Fine) || !count) return;
    unsigned slot = 0;
    if (format_.shift != 0.0) {
        scratch_[slot].resize(count);
        fineMixer_.mix(data, scratch_[slot].data(), count);
        data = scratch_[slot].data();
        slot ^= 1;
    }
    for (auto& stage : decimators_) {
        auto& output = scratch_[slot];
        stage.process(data, count, output);
        data = output.data();
        count = output.size();
        slot ^= 1;
    }
    collect(ProbeTap::Fine, count, fineRate_, [&](std::size_t i) { return data[i]; });
}

ProbeTransform::ProbeTransform(std::size_t size) : fft_(size), window_(makeWindow(size, WindowType::Hann)), work_(size) {
    double sum = std::accumulate(window_.begin(), window_.end(), 0.0);
    if (sum == 0.0) {
        // A two-point symmetric Hann window places both samples at a zero endpoint.
        std::fill(window_.begin(), window_.end(), 1.0f);
        sum = 2.0;
    }
    scale_ = 1.0 / (sum * sum);
    noiseBandwidthBins_ = size * std::inner_product(window_.begin(),window_.end(),window_.begin(),0.) * scale_;
}
ProbeSpectrum ProbeTransform::measure(const ProbeReading& in, ProbeTap tap) {
    return measure(in.samples, in.rate, in.format, tap);
}
ProbeSpectrum ProbeTransform::measure(std::span<const cf32> samples, double rate, const ProbeFormat& format, ProbeTap tap) {
    ProbeSpectrum result;
    const auto size = fft_.size();
    if (samples.size() != size || rate <= 0) return result;
    const bool real = tap == ProbeTap::Audio || tap == ProbeTap::Mpx;
    if (real && size >= 32) {
        if (!realFft_) { realFft_.emplace(size); realWork_.resize(size); }
        for (std::size_t i=0; i<size; ++i) realWork_[i] = samples[i].real() * window_[i];
        realFft_->forward(realWork_.data(), work_.data());
    } else {
        detail::streamKernels().windowIq(samples.data(), window_.data(), work_.data(), size);
        fft_.forward(work_.data());
    }
    result.binHz = rate / size;
    const double center = real || tap == ProbeTap::Fine ? 0.0 : format.shift;
    const double halfBand = format.bandwidth / 2;
    double bandPower = 0;
    unsigned bandBins = 0;
    std::vector<double> noise, passband, audio;
    if (tap==ProbeTap::Audio) audio.reserve(size/2+1);
    result.firstHz = real ? 0.0 : center - rate / 2;
    result.peakDb = -301.0;
    std::size_t peak = 0;
    for (std::size_t i = 0; i < (real ? size / 2 + 1 : size); ++i) {
        const double f = result.firstHz + i * result.binHz;
        if (tap == ProbeTap::Fine && std::abs(f) > 30.0) continue;
        const auto fftBin = real ? i : (i + size / 2) % size;
        const double p = std::norm(work_[fftBin]) * scale_ * (real && i && i != size / 2 ? 4.0 : 1.0);
        const float db = static_cast<float>(powerToDb(p));
        if (db > result.peakDb) { result.peakDb = db; result.peakHz = f; peak = result.db.size(); }
        result.db.push_back(db);
        if (tap == ProbeTap::Audio) audio.push_back(p);
        if (tap == ProbeTap::InputIf) {
            const double offset = std::abs(f - center);
            if (offset <= halfBand) { bandPower += p; ++bandBins; passband.push_back(p); }
            else if (offset > halfBand + std::max(3 * result.binHz, halfBand * 0.04)
                    && offset < std::min(rate * 0.47, halfBand + std::max(16 * result.binHz, halfBand * 0.5)))
                noise.push_back(p);
        }
    }
    if (tap == ProbeTap::Fine) result.firstHz = -std::floor(30.0 / result.binHz) * result.binHz;
    if (peak && peak + 1 < result.db.size()) {
        const double l = result.db[peak-1], r = result.db[peak+1];
        const double bend = l - 2 * result.peakDb + r;
        if (bend < -1e-8) result.peakHz += std::clamp((l-r) / (2*bend), -0.5, 0.5) * result.binHz;
    }
    if (!passband.empty() && bandPower>1e-20) {
        result.channelDb=powerToDb(bandPower/noiseBandwidthBins_);
        const auto quantile=[&](double fraction) {
            const double threshold=bandPower*fraction;
            double cumulative=0;
            for (size_t i=0;i<passband.size();++i) {
                if (cumulative+passband[i]>=threshold && passband[i]>0)
                    return (i+(threshold-cumulative)/passband[i])*result.binHz;
                cumulative+=passband[i];
            }
            return passband.size()*result.binHz;
        };
        result.occupiedHz=quantile(.995)-quantile(.005);
    }
    // Single-tone measurement on a Hann-windowed real audio spectrum. Exclude
    // DC and integrate lobes instead of comparing individual FFT bins.
    if (audio.size()>24) {
        const int end=int(audio.size())-1;
        const int fundamental=int(std::max_element(audio.begin()+3,audio.end()-2)-audio.begin());
        const double total=std::accumulate(audio.begin()+3,audio.end()-1,0.);
        auto lobe=[&](int center) {
            return std::accumulate(audio.begin()+std::max(3,center-2),audio.begin()+std::min(end,center+3),0.);
        };
        double signal=lobe(fundamental);
        if (fundamental>=6 && signal>total*.5 && signal>1e-15) {
            const auto logBin=[&](int i){return std::log(std::max(1e-30,audio[i]));};
            const double left=logBin(fundamental-1), mid=logBin(fundamental), right=logBin(fundamental+1);
            const double curvature=left+right-2*mid;
            const double fractional=fundamental+(curvature<0 ? std::clamp(.5*(left-right)/curvature,-.5,.5) : 0.);
            double harmonics=0, spur=0;
            for (int n=2;n<=10 && n*fractional<end-2;++n) harmonics+=lobe(int(std::lround(n*fractional)));
            for (int i=3;i<end-2;++i) {
                if (std::abs(i-fundamental)>4 && audio[i]>=audio[i-1] && audio[i]>audio[i+1]) spur=std::max(spur,lobe(i));
            }
            const double residual=std::max(total-signal,1e-24);
            result.tone=ProbeSpectrum::ToneMetrics{powerToDb(harmonics/signal),powerToDb(residual/signal),
                powerToDb(total/residual),powerToDb(signal/std::max(spur,1e-24))};
        }
    }
    if (noise.size() >= 8 && bandBins) {
        auto median = noise.begin() + noise.size()/2;
        std::nth_element(noise.begin(), median, noise.end());
        // Median-to-mean for periodogram bins in Gaussian noise. Scale adjacent
        // noise density to the same bandwidth as the in-channel power.
        const double noisePower = *median / std::log(2.0) * bandBins;
        if (noisePower > 1e-25 && bandPower > noisePower) {
            result.snrDb = powerToDb((bandPower - noisePower) / noisePower);
            result.snrValid = true;
        }
    }
    return result;
}
} // namespace sdrx
