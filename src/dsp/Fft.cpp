#include "dsp/Fft.h"
#include <fftw3.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>
#ifdef _WIN32
#include <windows.h>
#endif

namespace sdrx {
namespace detail {
bool cpuHasAvx2() {
#if defined(_WIN32) && (defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__))
    return IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != 0;
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    return __builtin_cpu_supports("avx2");
#else
    return false;
#endif
}

static_assert(sizeof(cf32) == sizeof(fftwf_complex) && std::is_trivially_copyable_v<cf32>);

// FFTW's planner and thread count are process-wide. Only execution is on
// the signal path. Never run cleanup while other receivers still own plans.
static unsigned threadLimit() {
    // Leave half of the logical processors free for acquisition, audio and DSP.
    auto limit=std::clamp(std::thread::hardware_concurrency()/2,1u,8u);
    if (const auto* option=std::getenv("SDRX_FFT_THREADS");option && option[0]>='1' && option[0]<='8' && option[1]==0)
        limit=std::min(limit,static_cast<unsigned>(option[0]-'0'));
    return limit;
}
struct Planner {
    std::mutex mutex, scheduler;
    std::condition_variable ready;
    const bool threaded = fftwf_init_threads()!=0;
    FftResources usage{threaded ? threadLimit():1};
    std::uint64_t next=0,serving=0;

    ~Planner() { if (threaded) fftwf_cleanup_threads(); }
    unsigned acquire(unsigned limit) {
        std::unique_lock lock(scheduler);
        const auto ticket=next++;
        ready.wait(lock,[&]{return serving==ticket && usage.active<usage.budget;});
        const auto share=std::max(1u,usage.budget/std::max(1u,usage.clients));
        const auto n=std::bit_floor(std::min({limit,share,usage.budget-usage.active}));
        usage.active+=n; usage.peak=std::max(usage.peak,usage.active);
        ++serving;
        ready.notify_all();
        return n;
    }
    void release(unsigned n) {
        std::lock_guard lock(scheduler);
        usage.active-=n;
        ready.notify_all();
    }
};

static Planner& planner() {
    static Planner instance;
    return instance;
}

struct FreePlan { void operator()(fftwf_plan p) const noexcept { fftwf_destroy_plan(p); } };
using Plan=std::unique_ptr<std::remove_pointer_t<fftwf_plan>,FreePlan>;
struct FftPlan {
    std::unique_ptr<fftwf_complex, decltype(&fftwf_free)> bins{nullptr, fftwf_free};
    std::unique_ptr<float, decltype(&fftwf_free)> time{nullptr, fftwf_free};
    std::array<Plan,4> forward;
    Plan inverse;
    unsigned limit=1, last=1;
    bool scheduled=false;
    int timeAlignment=0;
    fftwf_complex* output = nullptr;
    int alignment = 0;
    std::size_t length=0;
    void execute(fftwf_complex* in,fftwf_complex* out) {
        // Small filters and channelizers never enter the shared scheduler.
        if (scheduled) last=planner().acquire(limit);
        fftwf_execute_dft(forward[std::countr_zero(last)].get(),in,out);
        if (scheduled) planner().release(last);
    }
};

// Buffers stay with the plan. A cache hit transfers exclusive ownership,
// including for simultaneous real and complex transforms of the same size.
// Construct after planner() so plans are destroyed before FFTW cleanup.
struct IdlePlans {
    std::array<std::unique_ptr<FftPlan>,12> entries;
    std::size_t next=0;
    FftPlan* take(std::size_t n,bool real) {
        for (auto& p:entries)
            if (p && p->length==n && bool(p->time)==real) return p.release();
        return nullptr;
    }
    void put(FftPlan* plan) {
        entries[next].reset(plan);
        next=(next+1)%entries.size();
    }
};
static IdlePlans& idlePlans() { static IdlePlans pool; return pool; }

static PlanPtr makePlan(std::size_t n, bool real) {
    const std::size_t minimum = real ? 32 : 2;
    if (n < minimum || n > kMaxFftSize || (n & (n - 1))) throw std::invalid_argument("Unsupported FFT size");

    auto& state = planner();
    std::lock_guard lock(state.mutex);
    if (auto* previous=idlePlans().take(n,real)) return PlanPtr(previous);
    // On partial construction failure the local owner also unwinds under the lock.
    auto plan = std::make_unique<FftPlan>();
    plan->length=n;
    // Separating input/output avoids FFTW's buffered final pass on common
    // small spectra. Keep large transforms in-place to limit memory traffic.
    const bool separate = !real && n >= 1024 && n <= 16384;
    plan->bins.reset(fftwf_alloc_complex(real ? n / 2 + 1 : (separate ? 2 * n : n)));
    if (!plan->bins) throw std::bad_alloc();
    auto* bins = plan->bins.get();
    plan->alignment=fftwf_alignment_of(reinterpret_cast<float*>(bins));
    if (state.threaded) fftwf_plan_with_nthreads(1);
    const int size = static_cast<int>(n);
    if (real) {
        plan->time.reset(fftwf_alloc_real(n));
        if (!plan->time) throw std::bad_alloc();
        plan->timeAlignment=fftwf_alignment_of(plan->time.get());
        plan->forward[0].reset(fftwf_plan_dft_r2c_1d(size, plan->time.get(), bins, FFTW_ESTIMATE));
        plan->inverse.reset(fftwf_plan_dft_c2r_1d(size,bins,plan->time.get(),FFTW_ESTIMATE));
    } else {
        plan->output = separate ? bins + n : bins;
        const auto maxThreads=n<32768 ? 1u:std::min(n<131072 ? 4u:8u,state.usage.budget);
        for (unsigned count=1;count<=maxThreads;count*=2) {
            if (state.threaded) fftwf_plan_with_nthreads(int(count));
            auto& variant=plan->forward[std::countr_zero(count)];
            variant.reset(fftwf_plan_dft_1d(size,bins,plan->output,FFTW_FORWARD,FFTW_ESTIMATE));
            if (!variant) break;
            plan->limit=count;
        }
    }
    if (!plan->forward[0] || (real && !plan->inverse)) throw std::runtime_error("Unable to create FFTW3f plan");
    if (!real && n>=32768) {
        std::lock_guard guard(state.scheduler);
        ++state.usage.clients;
        plan->scheduled=true;
    }
    return PlanPtr(plan.release());
}

void PlanDeleter::operator()(FftPlan* p) const noexcept {
    std::lock_guard lock(planner().mutex);
    // Keep at most 12 unscheduled plans with <= 16K points (3 MiB scratch).
    if (p->length<=16384) { idlePlans().put(p); return; }
    if (p->scheduled) {
        std::lock_guard guard(planner().scheduler);
        --planner().usage.clients;
    }
    delete p;
}
} // namespace detail

Fft::Fft(std::size_t size) : size_(size), plan_(detail::makePlan(size, false)) {}

void Fft::forward(cf32* data) {
    // New-array execution requires the same alignment class as the planned data.
    auto* io = reinterpret_cast<fftwf_complex*>(data);
    const bool aligned = fftwf_alignment_of(reinterpret_cast<float*>(data)) == plan_->alignment;
    auto* input = aligned ? io : plan_->bins.get();
    auto* output = plan_->output == plan_->bins.get() ? input : plan_->output;
    if (!aligned) std::memcpy(input, data, size_ * sizeof(cf32));
    plan_->execute(input,output);
    if (output != io) std::memcpy(data, output, size_ * sizeof(cf32));
}

cf32* Fft::input() noexcept { return reinterpret_cast<cf32*>(plan_->bins.get()); }
const cf32* Fft::executePrepared() {
    plan_->execute(plan_->bins.get(),plan_->output);
    return reinterpret_cast<cf32*>(plan_->output);
}
unsigned Fft::lastWorkers() const noexcept { return plan_->last; }
FftResources Fft::resources() {
    auto& state=detail::planner();
    std::lock_guard lock(state.scheduler);
    return state.usage;
}

RealFft::RealFft(std::size_t size) : size_(size), plan_(detail::makePlan(size, true)) {}

void RealFft::forward(const float* time, cf32* bins) {
    auto* src=const_cast<float*>(time);
    auto* dst=reinterpret_cast<fftwf_complex*>(bins);
    if (fftwf_alignment_of(src)!=plan_->timeAlignment || static_cast<const void*>(time)==bins) {
        src=plan_->time.get(); std::copy_n(time,size_,src);
    }
    if (fftwf_alignment_of(reinterpret_cast<float*>(bins))!=plan_->alignment) dst=plan_->bins.get();
    fftwf_execute_dft_r2c(plan_->forward[0].get(),src,dst);
    if (dst==plan_->bins.get()) std::memcpy(bins,dst,(size_/2+1)*sizeof(cf32));
}

void RealFft::inverse(const cf32* bins, float* time) {
    // The destructive c2r plan with a scratch copy is faster for the audio
    // sizes than FFTW_PRESERVE_INPUT on the reference host.
    std::memcpy(plan_->bins.get(),bins,(size_/2+1)*sizeof(cf32));
    fftwf_execute(plan_->inverse.get());
    const auto* samples=plan_->time.get();
    const float scale = 1.f / float(size_);
    for (std::size_t i = 0; i < size_; ++i) time[i] = samples[i] * scale;
}
} // namespace sdrx
