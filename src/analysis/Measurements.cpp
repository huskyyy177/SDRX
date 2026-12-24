#include "analysis/Measurements.h"
#include "dsp/DspUtil.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>
#include <stdexcept>

namespace sdrx::audio {

float sample(Stereo frame, Component component) noexcept {
    switch (component) {
    case Component::Left: return frame.left;
    case Component::Right: return frame.right;
    case Component::Side: return (frame.left - frame.right) * .5f;
    default: return (frame.left + frame.right) * .5f;
    }
}

namespace {
struct Meter {
    double sum = 0, power = 0, low = 1e30, high = -1e30;
    void add(double x) {
        sum += x;
        power += x*x;
        low = std::min(low, x);
        high = std::max(high, x);
    }
    Level level(double frames) const {
        return {powerToDb(power/frames), powerToDb(std::max(low*low, high*high)), high-low};
    }
};
}

Levels measureLevels(std::span<const Stereo> audio, Component component) {
    Levels result;
    if (audio.empty()) return result;
    Meter left, right, selected;
    double dot = 0;
    for (const auto frame : audio) {
        left.add(frame.left);
        right.add(frame.right);
        selected.add(sample(frame, component));
        dot += double(frame.left)*frame.right;
    }
    const auto n = double(audio.size());
    result.left = left.level(n);
    result.right = right.level(n);
    result.selected = selected.level(n);
    result.clipped = std::max(result.left.peakDb, result.right.peakDb) >= 0;
    const auto l = left.power - left.sum*left.sum/n;
    const auto r = right.power - right.sum*right.sum/n;
    if (l > 1e-16*n && r > 1e-16*n)
        result.correlation = std::clamp((dot - left.sum*right.sum/n)/std::sqrt(l*r), -1., 1.);
    if (left.power > 1e-16*n && right.power > 1e-16*n)
        result.balanceDb = result.right.rmsDb - result.left.rmsDb;
    return result;
}

Scope scopeWindow(std::span<const Stereo> history, std::size_t frames,
                  Edge edge, Component source, float threshold) {
    const auto length = std::min(frames, history.size());
    Scope view{history.size()-length, length};
    if (edge == Edge::Free || length < 4 || frames > history.size()) return view;
    const auto pre = length / 4;
    for (std::size_t i = view.first + pre; i >= pre; --i) {
        const auto before = sample(history[i-1], source), now = sample(history[i], source);
        if (edge == Edge::Rising ? before < threshold && now >= threshold
                                 : before > threshold && now <= threshold)
            return {i-pre, length, pre, true};
    }
    return view; // Auto sweep, explicitly marked as unlocked.
}

double LoudnessMeter::Filter::run(double x, const std::array<double,5>& c) {
    const auto y = x*c[0] + z1;
    z1 = x*c[1] - y*c[3] + z2;
    z2 = x*c[2] - y*c[4];
    return y;
}

LoudnessMeter::LoudnessMeter(unsigned sampleRate) : rate_(sampleRate),
    factor_(sampleRate>=192000 ? 1 : sampleRate>=96000 ? 2 : 4) {
    if (rate_<8000 || rate_>192000) throw std::invalid_argument("Invalid loudness sample rate");
    // Bilinear K-weighting sections. Keep the RLB numerator unscaled as
    // specified for the 48 kHz reference realization.
    const double k=std::tan(kPi*1681.974450955533/rate_);
    const double q=.7071752369554196, vh=std::pow(10.,3.999843853973347/20),vb=std::pow(vh,.4996667741545416);
    const double a=1+k/q+k*k;
    shelfCoefficients_={(vh+vb*k/q+k*k)/a,2*(k*k-vh)/a,(vh-vb*k/q+k*k)/a,
                        2*(k*k-1)/a,(1-k/q+k*k)/a};
    const double h=std::tan(kPi*38.13547087602444/rate_), r=.5003270373238773, b=1+h/r+h*h;
    highpassCoefficients_={1.,-2.,1.,2*(h*h-1)/b,(1-h/r+h*h)/b};
    for (unsigned phase=1;phase<factor_;++phase) {
        auto& taps=phases_[phase-1];
        double sum=0;
        for (int i=0;i<int(taps.size());++i) {
            const double t=i-11.-double(phase)/factor_;
            const double w=.42+.5*std::cos(kPi*t/12.)+.08*std::cos(kTwoPi*t/12.);
            taps[i]=float(w*std::sin(kPi*t)/(kPi*t));
            sum+=taps[i];
        }
        for (float& v:taps) v/=float(sum);
    }
}
void LoudnessMeter::truePeak(Stereo frame) {
    maximum_=std::max(maximum_,double(std::max(std::abs(frame.left),std::abs(frame.right))));
    if (factor_==1) return;
    peakHistory_[peakPos_]=peakHistory_[peakPos_+24]=frame;
    peakPos_=(peakPos_+1)%24;
    const auto* data=peakHistory_.data()+peakPos_;
    for (unsigned p=1;p<factor_;++p) {
        float l=0,r=0;
        for (unsigned i=0;i<24;++i) {
            l+=phases_[p-1][i]*data[i].left;
            r+=phases_[p-1][i]*data[i].right;
        }
        maximum_=std::max(maximum_,double(std::max(std::abs(l),std::abs(r))));
    }
}
void LoudnessMeter::add(Stereo frame) {
    truePeak(frame);
    for (int c = 0; c < 2; ++c) {
        const double y = highpass_[c].run(shelf_[c].run(c ? frame.right : frame.left, shelfCoefficients_), highpassCoefficients_);
        power_ += y*y;
    }
    if (++samples_ != ((blocks_%10+1)*rate_)/10-((blocks_%10)*rate_)/10) return;
    levels_.truePeakDb=powerToDb(maximum_*maximum_);
    history_[blocks_++ % history_.size()] = power_ / samples_;
    power_ = 0;
    samples_ = 0;
    if (blocks_ < 4) return;
    const auto average = [&](unsigned count) {
        double sum = 0;
        for (unsigned i = 0; i < count; ++i) sum += history_[(blocks_-1-i) % history_.size()];
        return sum/count;
    };
    const auto lufs = [](double energy) { return -.691 + powerToDb(energy); };
    const auto block = average(4);
    levels_.momentary = lufs(block);
    if (blocks_ >= 30) levels_.shortTerm = lufs(average(30));
    if (blocks_>=30 && blocks_%10==0 && levels_.shortTerm>=-70.) {
        // EBU Tech 3342: 3 s blocks, one per second, -70 LUFS absolute
        // and -20 LU relative gate. Percentiles use 0.1 LU bins.
        auto& bucket=shortHistogram_[std::clamp(int(std::lround((levels_.shortTerm+70.)*10)),0,1000)];
        bucket.sum+=average(30);++bucket.count;
        Bucket all;
        for (const auto& entry:shortHistogram_) {all.sum+=entry.sum;all.count+=entry.count;}
        const auto first=std::clamp(int(std::ceil((lufs(all.sum/all.count)+50.)*10)),0,1000);
        std::uint64_t count=0;
        for (int i=first;i<=1000;++i) count+=shortHistogram_[i].count;
        auto percentile=[&](double p){
            auto target=std::uint64_t(std::ceil(count*p));
            for (int i=first;i<=1000;++i) {
                if (shortHistogram_[i].count>=target) return i*.1;
                target-=shortHistogram_[i].count;
            }
            return 100.;
        };
        levels_.rangeLu=count>=2 ? percentile(.95)-percentile(.1) : missing;
    }
    if (levels_.momentary < -70.) return;
    auto& bin = histogram_[std::clamp(int(std::lround((levels_.momentary+70.)*10)), 0, 1000)];
    bin.sum += block;
    ++bin.count;
    auto gated = [&](int start) {
        Bucket total;
        for (int i = start; i < int(histogram_.size()); ++i) {
            total.sum += histogram_[i].sum;
            total.count += histogram_[i].count;
        }
        return total.count ? lufs(total.sum/double(total.count)) : missing;
    };
    const auto relative = gated(0) - 10.;
    levels_.integrated = gated(std::clamp(int(std::lround((relative+70.)*10)), 0, 1000));
}

ToneMeter::ToneMeter(std::size_t n,double sampleRate) : window_(makeWindow(n, WindowType::Hann)),
    residual_(n), bins_(n/2+1), fitted_(n),rate_(sampleRate) {
    sum_ = std::accumulate(window_.begin(), window_.end(), 0.);
    for (double w : window_) energy_ += w*w;
}

void ToneMeter::reset() {
    stable_ = 0;
    previousHz_ = previousDb_ = 0;
}

Tone ToneMeter::measure(std::span<const float> signal, double expectedHz, bool overloaded, RealFft& fft) {
    auto reject = [this](ToneState state) { reset(); return Tone{state}; };
    if (!expectedHz) return reject(ToneState::Off);
    const auto n = signal.size();
    const double binHz = rate_/double(n);
    const auto limit=std::min(20000.,rate_*.5-binHz);
    if (n != window_.size() || n < 4096 || !(expectedHz >= std::max(20., 6*binHz) && expectedHz <= .495*limit))
        return reject(ToneState::Resolution);
    if (overloaded) return reject(ToneState::Clipped);
    const double mean = std::accumulate(signal.begin(), signal.end(), 0.)/double(n);
    double total = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double x = signal[i]-mean;
        residual_[i] = float(x*window_[i]);
        total += x*x;
    }
    fft.forward(residual_.data(), bins_.data());
    const auto peak = std::max_element(bins_.begin()+1, bins_.end(),
        [](cf32 a, cf32 b) { return std::norm(a) < std::norm(b); });
    double bin = double(peak - bins_.begin());
    if (total/double(n) < 1e-8 || std::abs(bin*binHz-expectedHz) > .01*expectedHz + binHz)
        return reject(ToneState::NoTone);

    // Refine the maximum of the continuous Hann periodogram. Centered time
    // keeps the derivatives well scaled even for a non-bin-centered test tone.
    using Complex = std::complex<double>;
    const double step = kTwoPi/double(n);
    for (int pass = 0; pass < 5; ++pass) {
        Complex value{}, first{}, second{}, phase{1,0};
        const auto rotation = std::polar(1., -bin*step);
        for (std::size_t i = 0; i < n; ++i) {
            const double t = (double(i)-.5*double(n-1))*step;
            const auto term = phase*((signal[i]-mean)*window_[i]);
            value += term;
            first += Complex(term.imag(), -term.real())*t;
            second -= term*(t*t);
            phase *= rotation;
        }
        const double curvature = std::norm(first) + (std::conj(value)*second).real();
        if (curvature >= -1e-16) return reject(ToneState::NoTone);
        const double correction = std::clamp(-(std::conj(value)*first).real()/curvature, -.3, .3);
        bin += correction;
        if (std::abs(correction) < 1e-10) break;
    }
    const double hz = bin*binHz;
    if (std::abs(hz-expectedHz) > .01*expectedHz) return reject(ToneState::NoTone);

    // Project successive harmonics after removing lower orders. Estimate
    // residual noise with a separate ENBW-normalized 20 Hz..20 kHz integral.
    std::fill(fitted_.begin(), fitted_.end(), mean);
    double fundamental = 0, distortion = 0;
    const unsigned last = std::min(10u, unsigned(limit/hz));
    std::array<double,9> harmonics{};
    for (unsigned order = 1; order <= last; ++order) {
        const auto rotation = std::polar(1., bin*step*order);
        Complex phase{1,0}, coefficient{};
        for (std::size_t i = 0; i < n; ++i) {
            coefficient += std::conj(phase)*((signal[i]-fitted_[i])*window_[i]);
            phase *= rotation;
        }
        coefficient *= 2./sum_;
        const auto power = .5*std::norm(coefficient);
        if (order == 1) fundamental = power;
        else {
            distortion += power;
            harmonics[order-2]=powerToDb(power/std::max(fundamental,1e-30));
        }
        phase = {1,0};
        for (std::size_t i = 0; i < n; ++i) {
            fitted_[i] += (coefficient*phase).real();
            phase *= rotation;
        }
    }
    if (fundamental < .95*total/double(n)) return reject(ToneState::Impure);
    // Reject DC independently to avoid a bias from a fractional final cycle.
    double dc = 0;
    for (std::size_t i = 0; i < n; ++i) dc += (signal[i]-fitted_[i])*window_[i];
    for (std::size_t i = 0; i < n; ++i) residual_[i] = float((signal[i]-fitted_[i]-dc/sum_)*window_[i]);
    fft.forward(residual_.data(), bins_.data());
    double noise = 0;
    for (auto k = std::size_t(std::ceil(20./binHz)); k<bins_.size() && k*binHz <= limit; ++k) noise += std::norm(bins_[k]);
    noise *= 2./(double(n)*energy_);
    if (distortion+noise > .01*fundamental) return reject(ToneState::Impure);
    const auto db = powerToDb(fundamental);
    if (std::abs(previousHz_-hz) > .001*hz || std::abs(previousDb_-db) > .5) stable_ = 0;
    previousHz_ = hz;
    previousDb_ = db;
    if (++stable_ < 3) return {ToneState::Unstable};
    return {ToneState::Locked, hz, powerToDb(fundamental/std::max(noise, 1e-30)),
        powerToDb(1.+fundamental/std::max(noise+distortion, 1e-30)),
        100.*std::sqrt(distortion/fundamental), 100.*std::sqrt((distortion+noise)/fundamental), last,harmonics};
}

} // namespace sdrx::audio
