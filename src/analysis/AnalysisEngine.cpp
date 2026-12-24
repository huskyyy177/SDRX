#include "analysis/AnalysisEngine.h"
#include "analysis/Alignment.h"
#include "dsp/StreamKernels.h"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <numeric>
#include <random>
#include <stdexcept>
#include <utility>

namespace sdrx::audio {
namespace {

struct Bin {
    double signal = 0, reference = 0;
    std::complex<double> cross{};
};

bool valid(Stereo x) {
    return std::isfinite(x.left) && std::isfinite(x.right) &&
           std::abs(x.left) <= 1e6f && std::abs(x.right) <= 1e6f;
}

void check(const Settings& s) {
    const auto& g = s.generator;
    if (s.sampleRate<8000 || s.sampleRate>192000)
        throw std::invalid_argument("Audio sample rate must be 8 to 192 kHz");
    if (s.referenceOnLeft && (s.component!=Component::Right || s.input.reference==Tap::Off))
        throw std::invalid_argument("Split measurement needs R and a reference");
    if ((s.imdFirstHz || s.imdSecondHz) && (s.testHz>0 || !std::isfinite(s.imdFirstHz) || !std::isfinite(s.imdSecondHz)))
        throw std::invalid_argument("Invalid two-tone test settings");
    if (s.filter.mode != FilterMode::Off && (s.testHz > 0 || s.imdFirstHz || s.imdSecondHz))
        throw std::invalid_argument("Disable the analysis filter for tone measurements");
    if (g.enabled && (g.kind<Excitation::Sine || g.kind>Excitation::Pink ||
        (g.kind==Excitation::Sine && !(s.testHz >= 20 && s.testHz <= 9900 && s.testHz<s.sampleRate*.5)) ||
        (g.kind!=Excitation::Sine && s.testHz>0) ||
        ((g.kind==Excitation::LogSweep || g.kind==Excitation::TwoTone || g.kind==Excitation::MultiTone) &&
         !(g.firstHz>=10 && g.lastHz>g.firstHz && g.lastHz<s.sampleRate*.5 && g.seconds>=.1 && g.seconds<=120)) ||
        !(g.levelDb >= -60 && g.levelDb <= -3) || !(g.harmonicPercent >= 0 && g.harmonicPercent <= 5) ||
        !(g.noiseDb >= -120 && g.noiseDb <= -40) || s.retainAudio))
        throw std::invalid_argument("Invalid internal reference signal");
    if (!std::has_single_bit(s.fftSize) || s.fftSize < 512 || s.fftSize > 16384 ||
        !s.averages || s.averages > 32 || !std::isfinite(s.testHz) || s.testHz < 0 ||
        s.window < WindowType::Rectangular || s.window > WindowType::Nuttall ||
        s.trace < Trace::Spectrum || s.trace > Trace::Transfer ||
        s.component < Component::Left || s.component > Component::Side)
        throw std::invalid_argument("Invalid audio analyzer settings");
}

// Accumulate phase in cycles so fractional frequencies also cross the one-second
// boundary continuously. This source never publishes onto the receiver bus.
template<class Consume>
void generateReference(const Settings& s,std::uint64_t frames,Consume consume) {
    const auto amplitude = std::pow(10.,s.generator.levelDb/20.);
    const auto second = s.generator.harmonicPercent*.01;
    std::minstd_rand random(4817);
    std::normal_distribution<double> noise(0.,1.);
    const double floor=std::pow(10.,s.generator.noiseDb/20.);
    const auto& g=s.generator;
    Packet p;
    p.token = 1;
    p.boundary=Boundary::Restart;
    p.frames = std::min(256u,s.sampleRate/200);
    double cycles = 0;
    const double increment = s.testHz/s.sampleRate;
    std::array<double,8> phases{};
    std::array<double,16> pink{};
    double pinkSum=0;
    unsigned mls=1;
    while (p.first<frames) {
        p.frames=unsigned(std::min<std::uint64_t>(p.frames,frames-p.first));
        for (unsigned i = 0; i < p.frames; ++i) {
            const auto index=p.first+i;
            double v=0;
            switch (g.kind) {
            case Excitation::Sine:
                v=std::sin(kTwoPi*cycles)+second*std::sin(2*kTwoPi*cycles);
                cycles+=increment;
                break;
            case Excitation::LogSweep: {
                const double position=std::fmod(index/double(s.sampleRate),g.seconds)/g.seconds;
                v=std::sin(kTwoPi*cycles);
                cycles+=g.firstHz*std::pow(g.lastHz/g.firstHz,position)/s.sampleRate;
                break;
            }
            case Excitation::TwoTone:
            case Excitation::MultiTone: {
                const int count=g.kind==Excitation::TwoTone ? 2 : 8;
                for (int j=0;j<count;++j) {
                    const auto hz=g.firstHz+(g.lastHz-g.firstHz)*j/(count-1);
                    v+=std::sin(kTwoPi*phases[j])/count;
                    phases[j]+=hz/s.sampleRate;
                    phases[j]-=std::floor(phases[j]);
                }
                break;
            }
            case Excitation::Mls:
                v=(mls&1u) ? 1. : -1.;
                mls=(mls>>1)^((mls&1u) ? 0xb400u : 0u);
                break;
            case Excitation::White: v=noise(random);break;
            case Excitation::Pink: {
                const auto j=std::min(15,std::countr_zero(index+1));
                pinkSum-=pink[j];pink[j]=noise(random);pinkSum+=pink[j];
                v=(pinkSum+noise(random))/std::sqrt(17.);
                break;
            }
            }
            cycles-=std::floor(cycles);
            const auto value=float(amplitude*v+(g.kind==Excitation::Sine ? floor*noise(random) : 0.));
            p.reference[i]=p.signal[i]={value,value};
        }
        if (!consume(p)) break;
        p.boundary=Boundary::None;
        p.first += p.frames;
    }
}

void runReference(std::stop_token stop, const Settings& s, AnalysisEngine& engine,
                  const AnalysisEngine::Output& output, std::atomic_bool& clearHold) {
    using Clock=std::chrono::steady_clock;
    auto next=Clock::now();
    generateReference(s,std::numeric_limits<std::uint64_t>::max(),[&](const Packet& p) {
        if (stop.stop_requested()) return false;
        if (clearHold.exchange(false, std::memory_order_relaxed)) engine.clearHold();
        engine.push(p,output);
        const auto duration=std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(double(p.frames)/s.sampleRate));
        // Avoid unbounded catch-up after standby.
        next=std::max(next+duration,Clock::now());
        std::this_thread::sleep_until(next);
        return true;
    });
}

// Three-point interpolation of the strongest AC component in log power.
void estimatePeak(Frame& f) {
    const auto& db = f.spectrum;
    const auto peak = std::max_element(db.begin()+1, db.end());
    if (*peak <= -200) return;
    const auto i = std::size_t(peak - db.begin());
    double delta = 0;
    f.peakDb = *peak;
    if (i+1 < db.size() && db[i-1] <= *peak) {
        const double left = db[i-1], right = db[i+1];
        const double curvature = left - 2.*db[i] + right;
        if (curvature < -1e-8) {
            delta = std::clamp(.5*(left-right)/curvature, -.5, .5);
            f.peakDb += .25*(right-left)*delta;
        }
    }
    f.peakHz = (double(i)+delta)*f.binHz;
}

} // namespace

struct AnalysisEngine::Impl {
    const Settings settings;
    const bool paired;
    const std::size_t n, bins, capacity;
    RealFft fft;
    std::unique_ptr<RealFft> padded;
    ToneMeter tone;
    LoudnessMeter loudness;
    MeasurementFilter filter;
    std::vector<float> window, input, time, hold, median;
    std::vector<cf32> signalBins, referenceBins;
    std::vector<Bin> mean, periods;
    // Mirrored rings keep the latest FFT window contiguous across wraparound.
    std::vector<Stereo> signal, reference, learnSignal, learnReference;
    Alignment alignment;
    std::optional<DelayEstimate> estimate;
    double appliedDelay=0;
    std::uint64_t token = 0, next = 0, count = 0, overloadUntil = 0;
    std::size_t head = 0;
    unsigned filled = 0, oldest = 0;
    int delay = 0, monitorRoute = -2;
    double sum = 0, energy = 0;

    explicit Impl(const Settings& s) : settings(s), paired(s.input.reference != Tap::Off),
        n(s.fftSize), bins(n/2+1), capacity(std::max(n, std::size_t(s.sampleRate/5))),
        fft(n), tone(n,s.sampleRate), loudness(s.sampleRate), filter(s.filter,s.sampleRate),
        window(makeWindow(n, s.window)), input(n), time(n), hold(bins, -300.f),
        median(bins), signalBins(bins), referenceBins(paired ? bins : 0),
        mean(bins), periods(bins*s.averages), signal(2*capacity), reference(paired ? n*2 : 0) {
        sum = std::accumulate(window.begin(), window.end(), 0.);
        for (double w : window) energy += w*w;
        if (s.trace == Trace::Autocorrelation) padded = std::make_unique<RealFft>(2*n);
    }

    void reset(int offset) {
        count = overloadUntil = head = filled = oldest = 0;
        delay = paired ? offset : 0;
        appliedDelay=delay;
        estimate.reset();
        learnSignal.clear();learnReference.clear();
        alignment.reset(appliedDelay);
        std::fill(mean.begin(), mean.end(), Bin{});
        std::fill(hold.begin(), hold.end(), -300.f);
        loudness = LoudnessMeter(settings.sampleRate);
        tone.reset();
        filter.reset();
    }

    void accept(Stereo y,Stereo x,std::uint64_t end,bool overload,const Output& output) {
        if (paired && !alignment.push(y,x)) return;
        if (settings.filter.mode != FilterMode::Off) y = filter.process(y);
        if (settings.referenceOnLeft) y.left=x.right;
        loudness.add(y);
        signal[head] = signal[head+capacity] = y;
        head = (head + 1) % capacity;
        if (paired) reference[count%n] = reference[count%n+n] = x;
        if (overload) overloadUntil = count + n;
        ++count;
        if (count >= n && (count-n) % (n/2) == 0) analyze(end, output);
    }

    void push(const Packet& packet, const Output& output) {
        if (packet.frames > Packet::capacity || packet.delay < -4800 || packet.delay > 4800)
            throw std::invalid_argument("Invalid audio packet");
        auto boundary = packet.boundary;
        if (boundary == Boundary::None) {
            if (token != packet.token) boundary = Boundary::Restart;
            else if (next != packet.first) boundary = Boundary::Overflow;
            else if ((paired && delay != packet.delay) || monitorRoute != packet.monitorRoute) boundary = Boundary::Route;
        }
        token = packet.token;
        monitorRoute = packet.monitorRoute;
        next = packet.first + packet.frames;
        if (boundary != Boundary::None) {
            reset(packet.delay);
            output({}, {packet.first, boundary, {}});
        }
        for (unsigned i = 0; i < packet.frames; ++i) {
            Stereo y = packet.signal[i], x = packet.reference[i];
            if (!valid(y) || (paired && !valid(x))) {
                reset(packet.delay);
                output({}, {packet.first+i, Boundary::InvalidSample, {}});
                continue;
            }
            const auto end=packet.first+i+1;
            if (paired && settings.autoAlign && !estimate) {
                learnSignal.push_back(y);learnReference.push_back(x);
                if (packet.overloaded) overloadUntil=learnSignal.size()+n;
                if (learnSignal.size()<std::max<std::size_t>(4096,n)) continue;
                estimate=estimateDelay(learnSignal,learnReference,settings.component,settings.sampleRate);
                if (estimate->reliable) appliedDelay=estimate->frames;
                alignment.reset(appliedDelay);
                // Replay this capture once through the aligned pipeline. No
                // fabricated leading samples and no discontinuity in end time.
                for (std::size_t k=0;k<learnSignal.size();++k)
                    accept(learnSignal[k],learnReference[k],end-learnSignal.size()+k+1,false,output);
                learnSignal.clear();learnReference.clear();
            } else {
                accept(y,x,end,packet.overloaded,output);
            }
        }
    }

    double transform(std::span<const Stereo> audio, std::vector<cf32>& dest) {
        double power = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const float x = sample(audio[i], settings.component);
            input[i] = x;
            time[i] = x*window[i];
            power += double(x)*x;
        }
        fft.forward(time.data(), dest.data());
        return power;
    }

    void analyze(std::uint64_t end, const Output& output) {
        const auto audio = std::span(signal).subspan(head+capacity-n, n);
        const auto refPower = paired ? transform(std::span(reference).subspan(count%n, n), referenceBins) : 0.;
        const auto power = transform(audio, signalBins);
        const bool full = filled == settings.averages;
        if (!full) ++filled;
        // Never skip a Welch segment. For short transforms, decimate only
        // presentation to at most 48 rows/s after processing the spectra.
        const bool present = (count-n) % settings.lineHop() == 0;
        Line row{end, Boundary::None, {}};
        row.delay = delay;
        row.appliedDelay=appliedDelay;
        row.monitorRoute = monitorRoute;
        if (present) row.bins.resize(bins);
        if (present && paired) row.reference.resize(bins);
        for (std::size_t k = 0; k < bins; ++k) {
            const auto y = std::complex<double>(signalBins[k]);
            const auto x = paired ? std::complex<double>(referenceBins[k]) : std::complex<double>{};
            const Bin current{std::norm(y), std::norm(x), y*std::conj(x)};
            auto& past = periods[oldest*bins+k];
            auto& acc = mean[k];
            if (full) {
                acc.signal -= past.signal;
                acc.reference -= past.reference;
                acc.cross -= past.cross;
            }
            acc.signal += current.signal;
            acc.reference += current.reference;
            acc.cross += current.cross;
            past = current;
            const auto db = float(powerToDb(current.signal*scale(k)));
            hold[k] = std::max(hold[k], db);
            if (present) row.bins[k] = db;
            if (present && paired) row.reference[k] = float(powerToDb(current.reference*scale(k)));
        }
        oldest = (oldest+1)%settings.averages;
        if (!present) return;
        auto frame = std::make_shared<Frame>();
        auto& f = *frame;
        f.end = end;
        f.binHz = settings.sampleRate/double(n);
        f.enbwHz = settings.sampleRate*energy/(sum*sum);
        f.averages = filled;
        f.delay = delay;
        f.appliedDelay=appliedDelay;
        if (estimate) {
            f.autoAligned=estimate->reliable;
            f.delayConfidence=estimate->correlation;
        }
        f.monitorRoute = monitorRoute;
        f.levels = measureLevels(audio, settings.component);
        f.overloaded = overloadUntil >= count;
        f.loudness = loudness.read();
        f.tone = tone.measure(input, settings.testHz, f.levels.clipped || f.overloaded, fft);
        if (settings.imdFirstHz || settings.imdSecondHz)
            f.intermod=measurement::twoTones(input,settings.sampleRate,settings.imdFirstHz,settings.imdSecondHz,
                                            f.levels.clipped || f.overloaded);
        const auto length = std::min<std::size_t>(settings.sampleRate/5, std::size_t(count));
        f.waveform.assign(signal.begin()+head+capacity-length, signal.begin()+head+capacity);
        if (settings.retainAudio) {
            const auto fresh = count == n ? n : settings.lineHop();
            row.pcm.assign(signal.begin()+head+capacity-fresh, signal.begin()+head+capacity);
        }
        if (paired && power > 1e-16*n && refPower > 1e-16*n) f.relativeDb = powerToDb(power/refPower);
        f.hold = hold;
        f.spectrum.resize(bins);
        if (paired) f.reference.resize(bins);
        for (std::size_t k = 0; k < bins; ++k) {
            f.spectrum[k] = float(powerToDb(mean[k].signal*scale(k)/filled));
            if (paired) f.reference[k] = float(powerToDb(mean[k].reference*scale(k)/filled));
            median[k] = float(mean[k].signal*density(k)/filled);
        }
        const auto middle = median.begin()+bins/2;
        std::nth_element(median.begin()+1, middle, median.end()-1);
        if (*middle > 1e-30f) f.floorDbHz = powerToDb(*middle);
        estimatePeak(f);
        if (settings.trace == Trace::Transfer && paired) transfer(f);
        if (settings.trace == Trace::Autocorrelation) autocorrelation(f);
        if (settings.trace == Trace::Cepstrum) cepstrum(f);
        output(std::move(frame), std::move(row));
    }

    double density(std::size_t k) const {
        return (k == 0 || k == n/2 ? 1. : 2.) / (settings.sampleRate * energy);
    }

    double scale(std::size_t k) const {
        if (settings.density) return density(k);
        return (k == 0 || k == n/2 ? 1. : 4.) / (sum*sum);
    }

    void transfer(Frame& f) {
        f.auxiliary.assign(bins, float(missing));
        f.coherence.assign(bins, float(missing));
        f.phaseDeg.assign(bins, float(missing));
        f.groupDelayMs.assign(bins,float(missing));
        if (filled < 2) return;
        std::vector<cf32> h(bins);
        std::size_t validBins=0;
        for (std::size_t i = 0; i < bins; ++i) {
            const auto& b = mean[i];
            if (b.reference <= 0 || b.signal <= 0 || b.reference*density(i)/filled < 1e-15) continue;
            const auto coherence = std::clamp(std::norm(b.cross)/(b.reference*b.signal), 0., 1.);
            f.coherence[i] = float(coherence);
            if (coherence >= .6) {
                const auto h1 = b.cross/b.reference;
                f.auxiliary[i] = float(powerToDb(std::norm(h1)));
                f.phaseDeg[i] = float(std::arg(h1)*(180./kPi));
                h[i]=cf32(h1);
                ++validBins;
            }
        }
        // Two adjacent phase increments, never a difference between wrapped
        // phase labels. Do not interpolate across low-coherence holes.
        for (std::size_t i=1;i+1<bins;++i) {
            if (!(std::abs(h[i-1])>0 && std::abs(h[i])>0 && std::abs(h[i+1])>0)) continue;
            const auto phase=std::arg(h[i+1]*std::conj(h[i]))+std::arg(h[i]*std::conj(h[i-1]));
            f.groupDelayMs[i]=float(-500.*phase/(kTwoPi*f.binHz));
        }
        // A sparse line spectrum cannot identify a broadband impulse.
        // Missing bins are explicitly zero in this band-limited estimate.
        if (validBins>=bins/8) {
            f.impulse.resize(n);
            fft.inverse(h.data(),f.impulse.data());
            std::rotate(f.impulse.begin(),f.impulse.begin()+n/2,f.impulse.end());
        }
    }

    void autocorrelation(Frame& f) {
        std::vector<float> values(2*n);
        const auto dc = std::accumulate(input.begin(), input.end(), 0.)/double(n);
        for (std::size_t i = 0; i < n; ++i) values[i] = float(input[i]-dc);
        std::vector<cf32> power(n+1);
        padded->forward(values.data(), power.data());
        for (auto& z : power) z = {std::norm(z), 0};
        padded->inverse(power.data(), values.data());
        if (values.front() <= 1e-16f) return;
        const auto norm = 1.f/values.front();
        values.resize(n);
        detail::streamKernels().scale(values.data(), values.size(), norm);
        f.auxiliary = std::move(values);
    }

    void cepstrum(Frame& f) {
        for (auto& z : signalBins) z = {std::log(std::max(1e-12f, std::abs(z))), 0};
        f.auxiliary.resize(n);
        fft.inverse(signalBins.data(), f.auxiliary.data());
        f.auxiliary.resize(n/2);
    }
};

AnalysisEngine::AnalysisEngine(const Settings& settings) {
    check(settings);
    impl_ = std::make_unique<Impl>(settings);
}
AnalysisEngine::~AnalysisEngine() = default;
void AnalysisEngine::push(const Packet& packet, const Output& output) { impl_->push(packet, output); }
void AnalysisEngine::referenceFrames(std::uint64_t frames,const Output& output) {
    if (!impl_->settings.generator.enabled || frames==0 || !output)
        throw std::invalid_argument("Expected an enabled reference and positive duration");
    generateReference(impl_->settings,frames,[&](const Packet& p) {
        impl_->push(p,output);
        return true;
    });
}
void AnalysisEngine::clearHold() { std::fill(impl_->hold.begin(), impl_->hold.end(), -300.f); }

AnalysisWorker::AnalysisWorker(std::shared_ptr<AudioStream> stream) : stream_(std::move(stream)) {
    if (!stream_) throw std::invalid_argument("An analysis worker needs an audio stream");
}
AnalysisWorker::~AnalysisWorker() { stop(); }

void AnalysisWorker::start(const Settings& settings) {
    check(settings);
    stop();
    pending_ = {};
    baseline_ = stream_->droppedFrames();
    const auto to = settings.generator.enabled ? Subscription{} : stream_->subscribe(settings.input);
    worker_ = std::jthread([this, settings, to](std::stop_token stop) {
        try {
            AnalysisEngine engine(settings);
            const AnalysisEngine::Output output = [this](FramePtr f, Line line) {
                publish(std::move(f), std::move(line));
            };
            if (settings.generator.enabled) return runReference(stop,settings,engine,output,clearHold_);
            Packet packet;
            while (!stop.stop_requested()) {
                if (clearHold_.exchange(false, std::memory_order_relaxed)) engine.clearHold();
                if (!stream_->read(packet)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(3));
                    continue;
                }
                if (packet.token == to.token) engine.push(packet, output);
            }
        } catch (const std::exception& e) {
            stream_->unsubscribe();
            std::lock_guard lock(mutex_);
            pending_.error = e.what();
            pending_.changed = true;
            pending_.latest.reset();
        }
    });
}

void AnalysisWorker::stop() {
    stream_->unsubscribe();
    worker_ = {};
    pending_ = {};
}

void AnalysisWorker::publish(FramePtr frame, Line line) {
    std::lock_guard lock(mutex_);
    if (line.boundary != Boundary::None) {
        if (line.boundary != Boundary::Restart) ++pending_.gaps;
        pending_.lastBoundary = line.boundary;
    }
    pending_.changed = true;
    pending_.latest = std::move(frame);
    if (pending_.lines.size() >= 128) {
        pending_.skippedLines += pending_.lines.size();
        pending_.lines.clear();
        pending_.lines.push_back({line.end, Boundary::Overflow, {}});
    }
    pending_.lines.push_back(std::move(line));
}

Update AnalysisWorker::take() {
    std::lock_guard lock(mutex_);
    Update result;
    result.lines.swap(pending_.lines);
    result.changed = std::exchange(pending_.changed, false);
    result.latest = pending_.latest;
    result.gaps = pending_.gaps;
    result.lastBoundary = pending_.lastBoundary;
    result.error = pending_.error;
    result.skippedLines = pending_.skippedLines;
    result.dropped = stream_->droppedFrames() - baseline_;
    return result;
}

} // namespace sdrx::audio
